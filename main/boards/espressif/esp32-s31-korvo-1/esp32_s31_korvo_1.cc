#include "wifi_board.h"
#include "button.h"
#include "codecs/es8389_audio_codec.h"
#include "display/lcd_display.h"
#include "config.h"
#include "esp32_camera.h"

#include <driver/i2c_master.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_lcd_touch_gt1151.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>

namespace {
constexpr char kTag[] = "S31Korvo";

class KorvoAudioCodec final : public Es8389AudioCodec {
public:
    explicit KorvoAudioCodec(i2c_master_bus_handle_t bus)
        : Es8389AudioCodec(bus, I2C_NUM_0, AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
                           AUDIO_I2S_GPIO_MCLK, AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS,
                           AUDIO_I2S_GPIO_DOUT, AUDIO_I2S_GPIO_DIN, AUDIO_CODEC_PA_PIN,
                           AUDIO_CODEC_ES8389_ADDR, /*use_mclk=*/false, DuplexMode::DualMic, I2S_NUM_1) {
        input_gain_ = 24.0f;
    }
};

// Korvo-1 使用单个 PSRAM 帧缓冲和 LVGL 局部 DMA 更新。
// RgbLcdDisplay 的防撕裂模式需要两个全屏帧缓冲。
class KorvoDisplay final : public LcdDisplay {
public:
    explicit KorvoDisplay(esp_lcd_panel_handle_t panel)
        : LcdDisplay(nullptr, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT) {
        lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
        ESP_ERROR_CHECK(lvgl_port_init(&port));
        const lvgl_port_display_cfg_t config = {
            .panel_handle = panel,
            .buffer_size = DISPLAY_WIDTH * 40,
            .double_buffer = false,
            .hres = DISPLAY_WIDTH,
            .vres = DISPLAY_HEIGHT,
            .color_format = LV_COLOR_FORMAT_RGB565,
            .flags = {.buff_dma = true},
        };
        const lvgl_port_display_rgb_cfg_t rgb = {};
        display_ = lvgl_port_add_disp_rgb(&config, &rgb);
        ESP_ERROR_CHECK(display_ ? ESP_OK : ESP_FAIL);
        SetupUI();
    }
};
}  // namespace

class Esp32S31Korvo1 : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    Button boot_button_{BOOT_BUTTON_GPIO};
    KorvoDisplay* display_ = nullptr;
    Esp32Camera* camera_ = nullptr;

    void InitializeDisplay() {
        // ESP32-S31-Korvo-1 BSP 1.0.0~1, 800x480 SUB3 panel timings.
        const esp_lcd_rgb_panel_config_t config = {
            .clk_src = LCD_CLK_SRC_PLL160M,
            .timings = {
                .pclk_hz = 18000000,
                .h_res = DISPLAY_WIDTH,
                .v_res = DISPLAY_HEIGHT,
                .hsync_pulse_width = 40,
                .hsync_back_porch = 40,
                .hsync_front_porch = 48,
                .vsync_pulse_width = 23,
                .vsync_back_porch = 32,
                .vsync_front_porch = 13,
                .flags = {.pclk_active_neg = true},
            },
            .data_width = 16,
            .in_color_format = LCD_COLOR_FMT_RGB565,
            .num_fbs = 1,
            .dma_burst_size = 64,
            .hsync_gpio_num = LCD_RGB_HSYNC,
            .vsync_gpio_num = LCD_RGB_VSYNC,
            .de_gpio_num = LCD_RGB_DE,
            .pclk_gpio_num = LCD_RGB_PCLK,
            .disp_gpio_num = LCD_RGB_DISP,
            .data_gpio_nums = LCD_RGB_DATA_PINS,
            .flags = {.fb_in_psram = true},
        };
        esp_lcd_panel_handle_t panel = nullptr;
        ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&config, &panel));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
        display_ = new KorvoDisplay(panel);
        ESP_LOGI(kTag, "RGB565 LCD ready: %dx%d", DISPLAY_WIDTH, DISPLAY_HEIGHT);
    }

    void InitializeTouch() {
        esp_err_t result = i2c_master_probe(i2c_bus_, ESP_LCD_TOUCH_IO_I2C_GT1151_ADDRESS, 100);
        if (result != ESP_OK) {
            ESP_LOGW(kTag, "GT1151 unavailable: %s", esp_err_to_name(result));
            return;
        }
        const esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_GT1151_CONFIG();
        esp_lcd_panel_io_handle_t io = nullptr;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_, &io_config, &io));
        const esp_lcd_touch_config_t config = {
            .x_max = DISPLAY_WIDTH,
            .y_max = DISPLAY_HEIGHT,
            .rst_gpio_num = GPIO_NUM_NC,
            .int_gpio_num = GPIO_NUM_NC,
        };
        esp_lcd_touch_handle_t touch = nullptr;
        result = esp_lcd_touch_new_i2c_gt1151(io, &config, &touch);
        if (result != ESP_OK) {
            ESP_LOGW(kTag, "GT1151 initialization failed: %s", esp_err_to_name(result));
            ESP_ERROR_CHECK(esp_lcd_panel_io_del(io));
            return;
        }
        const lvgl_port_touch_cfg_t touch_config = {
            .disp = display_->GetLvglDisplay(),
            .handle = touch,
        };
        ESP_ERROR_CHECK(lvgl_port_add_touch(&touch_config) ? ESP_OK : ESP_FAIL);
        ESP_LOGI(kTag, "GT1151 touch ready");
    }

    static std::optional<Esp32Camera::Orientation> GetCameraOrientation(uint16_t sensor_pid) {
        switch (sensor_pid) {
            case 0x3660:
                ESP_LOGI(kTag, "OV3660: enabling horizontal and vertical flip");
                return Esp32Camera::Orientation{true, true};
            case 0xda4a:
                ESP_LOGI(kTag, "SC101IOT: disabling horizontal and vertical flip");
                return Esp32Camera::Orientation{false, false};
            default:
                ESP_LOGW(kTag, "Unknown camera PID=0x%04x; keeping sensor-native orientation",
                         sensor_pid);
                return std::nullopt;
        }
    }

    void InitializeCamera() {
        static esp_cam_ctlr_dvp_pin_config_t dvp_pin_config = {
            .data_width = CAM_CTLR_DATA_WIDTH_8,
            .data_io = {
                [0] = CAMERA_PIN_D0,
                [1] = CAMERA_PIN_D1,
                [2] = CAMERA_PIN_D2,
                [3] = CAMERA_PIN_D3,
                [4] = CAMERA_PIN_D4,
                [5] = CAMERA_PIN_D5,
                [6] = CAMERA_PIN_D6,
                [7] = CAMERA_PIN_D7,
            },
            .vsync_io = CAMERA_PIN_VSYNC,
            .de_io = CAMERA_PIN_HREF,
            .pclk_io = CAMERA_PIN_PCLK,
            .xclk_io = CAMERA_PIN_XCLK,
        };

        // 参数以官方 factory demo 的 BSP 实测值为准：
        // SCCB 复用 codec 的 I2C 总线（10kHz），XCLK 20MHz。
        esp_video_init_sccb_config_t sccb_config = {
            .init_sccb = false,
            .i2c_handle = i2c_bus_,
            .freq = CAMERA_SCCB_FREQ_HZ,
        };

        esp_video_init_dvp_config_t dvp_config = {
            .sccb_config = sccb_config,
            .reset_pin = CAMERA_PIN_RESET,
            .pwdn_pin = CAMERA_PIN_PWDN,
            .dvp_pin = dvp_pin_config,
            .xclk_freq = CAMERA_XCLK_FREQ_HZ,
        };

        esp_video_init_config_t video_config = {
            .dvp = &dvp_config,
        };

        camera_ = new Esp32Camera(video_config, nullptr, GetCameraOrientation);
    }

public:
    Esp32S31Korvo1() {
        i2c_master_bus_config_t bus_config = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags = {.enable_internal_pullup = true},
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &i2c_bus_));
        InitializeDisplay();
        InitializeTouch();
        InitializeCamera();
        boot_button_.BindSystemActions();
    }

    Display* GetDisplay() override {
        return display_;
    }

    Camera* GetCamera() override {
        return camera_ && camera_->IsAvailable() ? camera_ : nullptr;
    }

    AudioCodec* GetAudioCodec() override {
        static KorvoAudioCodec codec(i2c_bus_);
        return &codec;
    }
};

DECLARE_BOARD(Esp32S31Korvo1);
