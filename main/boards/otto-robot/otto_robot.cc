#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>
#include <esp_rom_sys.h>

#include "application.h"
#include "codecs/no_audio_codec.h"
#include "button.h"
#include "config.h"
#include "display/lcd_display.h"
#include "lamp_controller.h"
#include "led/single_led.h"
#include "mcp_server.h"
#include "power_manager.h"
#include "system_reset.h"
#include "wifi_board.h"
#include "esp32_camera.h"
#include "websocket_control_server.h"

#define TAG "OttoRobot"

extern void InitializeOttoController(const HardwareConfig& hw_config);

class OttoRobot : public WifiBoard {
private:
    LcdDisplay* display_;
    PowerManager* power_manager_;
    Button boot_button_;
    WebSocketControlServer* ws_control_server_;
    HardwareConfig hw_config_;
    AudioCodec* audio_codec_;
    Esp32Camera *camera_;
    
    bool DetectHardwareVersion() {
        constexpr gpio_num_t kDetectGpio15 = GPIO_NUM_15;
        constexpr gpio_num_t kDetectGpio16 = GPIO_NUM_16;
        constexpr int kStableSampleCount = 8;
        constexpr uint32_t kSettleTimeUs = 5000;
        constexpr uint32_t kSampleIntervalUs = 1000;

        gpio_config_t detect_config = {
            .pin_bit_mask = (1ULL << kDetectGpio15) | (1ULL << kDetectGpio16),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_ENABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t ret = gpio_config(&detect_config);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "板型识别 GPIO 初始化失败: %s", esp_err_to_name(ret));
            return false;
        }

        esp_rom_delay_us(kSettleTimeUs);
        for (int sample = 0; sample < kStableSampleCount; ++sample) {
            int gpio15_level = gpio_get_level(kDetectGpio15);
            int gpio16_level = gpio_get_level(kDetectGpio16);
            if (gpio15_level == 0 || gpio16_level == 0) {
                ESP_LOGI(TAG, "板型识别: GPIO15=%d GPIO16=%d，判定为无摄像头版", gpio15_level,
                         gpio16_level);
                return false;
            }
            if (sample + 1 < kStableSampleCount) {
                esp_rom_delay_us(kSampleIntervalUs);
            }
        }

        ESP_LOGI(TAG, "板型识别: GPIO15/GPIO16 稳定为高，判定为摄像头版");
        return true;
    }

    void InitializePowerManager() {
        power_manager_ = new PowerManager(
            hw_config_.power_charge_detect_pin,
            hw_config_.power_adc_unit,
            hw_config_.power_adc_channel
        );
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = hw_config_.display_mosi_pin;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = hw_config_.display_clk_pin;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeLcdDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = hw_config_.display_cs_pin;
        io_config.dc_gpio_num = hw_config_.display_dc_pin;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = hw_config_.display_rst_pin;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;

        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);

        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);

        display_ = new SpiLcdDisplay(
            panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
    }

    void InitializeOttoController() {
        ::InitializeOttoController(hw_config_);
    }
    
public:
    const HardwareConfig& GetHardwareConfig() const {
        return hw_config_;
    }
    
private:

    void InitializeWebSocketControlServer() {
        ws_control_server_ = new WebSocketControlServer();
        if (!ws_control_server_->Start(8080)) {
            delete ws_control_server_;
            ws_control_server_ = nullptr;
        }
    }

    void StartNetwork() override {
        WifiBoard::StartNetwork();
        vTaskDelay(pdMS_TO_TICKS(1000));
        
        InitializeWebSocketControlServer();
    }

    static std::optional<Esp32Camera::Orientation> CameraOrientation(uint16_t pid) {
        // GC2145 模组相对两款 OV 模组旋转了 180°。
        switch (pid) {
            case 0x26:    // esp_cam_sensor 的 OV2640 PID 只包含高字节
            case 0x3660:
                return Esp32Camera::Orientation{true, true};
            case 0x2145:
                return Esp32Camera::Orientation{false, false};
            default:
                return std::nullopt;
        }
    }

    void InitializeCamera() {
        static esp_cam_ctlr_dvp_pin_config_t dvp_pin_config = {
            .data_width = CAM_CTLR_DATA_WIDTH_8,
            .data_io = {
                [0] = CAMERA_D0,
                [1] = CAMERA_D1,
                [2] = CAMERA_D2,
                [3] = CAMERA_D3,
                [4] = CAMERA_D4,
                [5] = CAMERA_D5,
                [6] = CAMERA_D6,
                [7] = CAMERA_D7,
            },
            .vsync_io = CAMERA_VSYNC,
            .de_io = CAMERA_HSYNC,
            .pclk_io = CAMERA_PCLK,
            .xclk_io = CAMERA_XCLK,
        };

        esp_video_init_sccb_config_t sccb_config = {
            .init_sccb = true,
            .i2c_config = {
                .port = I2C_NUM_0,
                .scl_pin = hw_config_.i2c_scl_pin,
                .sda_pin = hw_config_.i2c_sda_pin,
            },
            .freq = 100000,
        };

        esp_video_init_dvp_config_t dvp_config = {
            .sccb_config = sccb_config,
            .reset_pin = CAMERA_RESET,
            .pwdn_pin = CAMERA_PWDN,
            .dvp_pin = dvp_pin_config,
            .xclk_freq = CAMERA_XCLK_FREQ,
        };

        esp_video_init_config_t video_config = {
            .dvp = &dvp_config,
        };

        camera_ = new Esp32Camera(video_config, nullptr, CameraOrientation);
        if (!camera_->IsAvailable()) {
            ESP_LOGW(TAG, "Camera unavailable");
            delete camera_;
            camera_ = nullptr;
        }
    }

    void InitializeAudioCodec() {
        if (hw_config_.audio_use_simplex) {
            audio_codec_ = new NoAudioCodecSimplex(
                hw_config_.audio_input_sample_rate,
                hw_config_.audio_output_sample_rate,
                hw_config_.audio_i2s_spk_gpio_bclk,
                hw_config_.audio_i2s_spk_gpio_lrck,
                hw_config_.audio_i2s_spk_gpio_dout,
                hw_config_.audio_i2s_mic_gpio_sck,
                hw_config_.audio_i2s_mic_gpio_ws,
                hw_config_.audio_i2s_mic_gpio_din
            );
        } else {
            audio_codec_ = new NoAudioCodecDuplex(
                hw_config_.audio_input_sample_rate,
                hw_config_.audio_output_sample_rate,
                hw_config_.audio_i2s_gpio_bclk,
                hw_config_.audio_i2s_gpio_ws,
                hw_config_.audio_i2s_gpio_dout,
                hw_config_.audio_i2s_gpio_din
            );
        }
    }

public:
    OttoRobot() : boot_button_(BOOT_BUTTON_GPIO),
                  audio_codec_(nullptr),
                  camera_(nullptr) {
        
        // 摄像头版 GPIO15/16 有外部上拉，模组缺失时仍须使用该版接线。
        const bool is_camera_board = DetectHardwareVersion();
        hw_config_ = is_camera_board ? CAMERA_VERSION_CONFIG : NON_CAMERA_VERSION_CONFIG;

        InitializeSpi();
        InitializeLcdDisplay();
        InitializeButtons();
        InitializePowerManager();
        InitializeAudioCodec();
        
        if (is_camera_board) {
            InitializeCamera();
        }
        
        InitializeOttoController();
        ws_control_server_ = nullptr;
        GetBacklight()->RestoreBrightness();
    }

    virtual AudioCodec *GetAudioCodec() override {
        return audio_codec_;
    }

    virtual Display* GetDisplay() override { 
        return display_; 
    }

    virtual Backlight* GetBacklight() override {
        static PwmBacklight* backlight = nullptr;
        if (backlight == nullptr) {
            backlight = new PwmBacklight(hw_config_.display_backlight_pin, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        }
        return backlight;
    }
    
    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        charging = power_manager_->IsCharging();
        discharging = !charging;
        level = power_manager_->GetBatteryLevel();
        return true;
    }

    virtual Camera *GetCamera() override { 
        return camera_;
    }
};

DECLARE_BOARD(OttoRobot);
