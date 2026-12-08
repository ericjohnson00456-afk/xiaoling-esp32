#include "wifi_board.h"
#include "codecs/es8311_audio_codec.h"
#include "display/lcd_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "i2c_device.h"
#include "ui/i18n/lang_config.h"
#include "backlight.h"
#include "power_save_timer.h"
#include <driver/i2c_master.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_gc9a01.h>
#include <driver/spi_common.h>
#include <esp_log.h>
#include <wifi_manager.h>
#include <freertos/task.h>
#include <algorithm>
#include "M5IOE1.h"
#include "M5PM1.h"
#include "esp_timer.h"

#define TAG "M5StackChainCaptainBoard"

// HSD015BPN2-A0 240x240 panel with JD9853A controller.
// Initialization values are aligned with M5GFX Panel_JD9853.
static const gc9a01_lcd_init_cmd_t kJd9853aInitCommands[] = {
    {0x01, nullptr, 0, 20},
    {0xDF, (uint8_t[]){0x98, 0x53}, 2, 0},
    {0xDE, (uint8_t[]){0x00}, 1, 0},
    {0xB2, (uint8_t[]){0x38}, 1, 0},
    {0xB7, (uint8_t[]){0x00, 0x29, 0x00, 0x51}, 4, 0},
    {0xBB, (uint8_t[]){0x28, 0x2F, 0x55, 0x73, 0x63, 0xF0}, 6, 0},
    {0xC0, (uint8_t[]){0x22, 0xA2}, 2, 0},
    {0xC1, (uint8_t[]){0x12}, 1, 0},
    {0xC3, (uint8_t[]){0x7D, 0x08, 0x08, 0x0C, 0xC2, 0x72, 0x22, 0x88}, 8, 0},
    {0xC4, (uint8_t[]){0x00, 0x00, 0xA0, 0x79, 0x0A, 0x0B, 0x16, 0x79,
                       0x0A, 0x0B, 0x16, 0x82}, 12, 0},
    {0xC8, (uint8_t[]){0x3F, 0x29, 0x23, 0x20, 0x27, 0x2D, 0x2A, 0x2B,
                       0x2A, 0x28, 0x25, 0x17, 0x12, 0x0D, 0x07, 0x02,
                       0x3F, 0x29, 0x23, 0x20, 0x27, 0x2D, 0x2A, 0x2B,
                       0x2A, 0x28, 0x25, 0x17, 0x12, 0x0D, 0x07, 0x02}, 32, 0},
    {0xD0, (uint8_t[]){0x04, 0x04, 0x6A, 0x1C, 0x03}, 5, 0},
    {0xD7, (uint8_t[]){0x00, 0x20}, 2, 0},
    {0xE6, (uint8_t[]){0x10}, 1, 0},
    {0xDE, (uint8_t[]){0x01}, 1, 0},
    {0xBB, (uint8_t[]){0x04}, 1, 0},
    {0xD7, (uint8_t[]){0x12}, 1, 0},
    {0xB7, (uint8_t[]){0x03, 0x13, 0xE5, 0x38, 0x38}, 5, 0},
    {0xC1, (uint8_t[]){0x14, 0x15, 0xC0}, 3, 0},
    {0xC2, (uint8_t[]){0x06, 0x3A}, 2, 0},
    {0xC4, (uint8_t[]){0x72, 0x12}, 2, 0},
    {0xBE, (uint8_t[]){0x00}, 1, 0},
    {0xDE, (uint8_t[]){0x00}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x36, (uint8_t[]){0x00}, 1, 0},
    {0x3A, (uint8_t[]){0x05}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x00, 0x00, 0xEF}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x00, 0xEF}, 4, 0},
    {0x11, nullptr, 0, 120},
    {0x29, nullptr, 0, 10},
};



typedef enum {
    BSP_PA_MODE_1 = 1,
    BSP_PA_MODE_2 = 2,
    BSP_PA_MODE_3 = 3,
    BSP_PA_MODE_4 = 4,
} bsp_pa_mode_t;

class ChainCaptainBacklight : public Backlight {
public:
    explicit ChainCaptainBacklight(M5IOE1& ioe) : ioe_(ioe) {}

protected:
    void SetBrightnessImpl(uint8_t brightness) override {
        ioe_.setPwmDuty(M5IOE1_PWM_CH3, brightness, false, true);
    }

private:
    M5IOE1& ioe_;
};

class M5StackChainCaptainBoard : public WifiBoard {
private:
    Button boot_button_;
    Button volume_up_button_;
    Button volume_down_button_;
    LcdDisplay* display_;
    i2c_master_bus_handle_t i2c_bus_;
    M5PM1 pmic_;
    M5IOE1 ioe_;
    ChainCaptainBacklight* backlight_ = nullptr;
    PowerSaveTimer* power_save_timer_ = nullptr;
    TaskHandle_t pmic_irq_task_ = nullptr;
    bool pa_pin_configured = false;

    static void IRAM_ATTR PmicIrqHandler(void* arg) {
        auto* board = static_cast<M5StackChainCaptainBoard*>(arg);
        if (board->pmic_irq_task_ == nullptr) {
            return;
        }
        BaseType_t high_task_woken = pdFALSE;
        vTaskNotifyGiveFromISR(board->pmic_irq_task_, &high_task_woken);
        if (high_task_woken == pdTRUE) {
            portYIELD_FROM_ISR(high_task_woken);
        }
    }

    static void PmicIrqTaskEntry(void* arg) {
        static_cast<M5StackChainCaptainBoard*>(arg)->ProcessPmicInterrupts();
    }

    void ProcessPmicInterrupts() {
        while (true) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

            uint8_t button_status = 0;
            if (pmic_.irqGetBtnStatus(&button_status, M5PM1_CLEAN_ALL) == M5PM1_OK && button_status != 0) {
                ESP_LOGD(TAG, "M5PM1 button IRQ: 0x%02x", button_status);
            }
            pmic_.irqClearGpioAll();
            pmic_.irqClearSysAll();
        }
    }

    esp_err_t bsp_audio_set_pa_mode(bsp_pa_mode_t mode) {
        if (!pa_pin_configured) {
            gpio_config_t pa_io_conf = {
                .pin_bit_mask = (1ULL << AUDIO_CODEC_GPIO_PA),
                .mode = GPIO_MODE_OUTPUT,
                .pull_up_en = GPIO_PULLUP_DISABLE,
                .pull_down_en = GPIO_PULLDOWN_DISABLE,
                .intr_type = GPIO_INTR_DISABLE,
            };
            gpio_config(&pa_io_conf);
            gpio_set_level(AUDIO_CODEC_GPIO_PA, 1);
            pa_pin_configured = true;
        }

        if (mode < BSP_PA_MODE_1 || mode > BSP_PA_MODE_4) {
            ESP_LOGE(TAG, "Invalid PA mode: %d", mode);
            return ESP_ERR_INVALID_ARG;
        }
        if (!pa_pin_configured) {
            ESP_LOGE(TAG, "PA pin not configured");
            return ESP_ERR_INVALID_STATE;
        }

        ESP_LOGI(TAG, "Setting PA mode to %d", mode);
        gpio_set_level(AUDIO_CODEC_GPIO_PA, 0);
        vTaskDelay(pdMS_TO_TICKS(2));
        for (int i = 0; i < mode; i++) {
            gpio_set_level(AUDIO_CODEC_GPIO_PA, 1);
            esp_rom_delay_us(5);
            gpio_set_level(AUDIO_CODEC_GPIO_PA, 0);
            esp_rom_delay_us(5);
        }
        gpio_set_level(AUDIO_CODEC_GPIO_PA, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_LOGI(TAG, "PA mode %d set successfully", mode);
        return ESP_OK;
    }

    void InitializeI2c() {
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = { .enable_internal_pullup = 1 },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));

        if (ioe_.begin(i2c_bus_, 0x4F, M5IOE1_I2C_FREQ_100K, M5IOE1_INT_MODE_POLLING) != M5IOE1_OK) {
            ESP_LOGE(TAG, "M5IOE1 begin failed");
            return;
        }

        if (pmic_.begin(i2c_bus_, M5PM1_DEFAULT_ADDR, M5PM1_I2C_FREQ_100K) != M5PM1_OK) {
            ESP_LOGE(TAG, "M5PM1 begin failed");
            return;
        }

        gpio_config_t pmic_irq_io_conf = {
            .pin_bit_mask = (1ULL << PMIC_IRQ_GPIO),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_NEGEDGE,
        };
        ESP_ERROR_CHECK(gpio_config(&pmic_irq_io_conf));

        esp_err_t isr_service_result = gpio_install_isr_service(0);
        if (isr_service_result != ESP_OK && isr_service_result != ESP_ERR_INVALID_STATE) {
            ESP_ERROR_CHECK(isr_service_result);
        }
        ESP_ERROR_CHECK(gpio_isr_handler_add(PMIC_IRQ_GPIO, PmicIrqHandler, this));
        if (xTaskCreate(PmicIrqTaskEntry, "m5pm1_irq", 3072, this, 5, &pmic_irq_task_) != pdPASS) {
            ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
        }

        pmic_.irqSetGpioMaskAll(M5PM1_IRQ_MASK_ENABLE);
        pmic_.irqSetSysMaskAll(M5PM1_IRQ_MASK_ENABLE);
        pmic_.irqClearGpioAll();
        pmic_.irqClearSysAll();
        pmic_.irqClearBtnAll();
        pmic_.irqSetBtnMaskAll(M5PM1_IRQ_MASK_ENABLE);
        pmic_.gpioSetFunc(PMIC_PIN_IRQ, M5PM1_GPIO_FUNC_IRQ);
        pmic_.irqSetBtnMaskAll(M5PM1_IRQ_MASK_DISABLE);
        if (gpio_get_level(PMIC_IRQ_GPIO) == 0) {
            xTaskNotifyGive(pmic_irq_task_);
        }

        // PORT.B power enable
        pmic_.gpioSetMode(PMIC_PIN_BOOST_ENABLE, M5PM1_GPIO_MODE_OUTPUT);
        pmic_.digitalWrite(PMIC_PIN_BOOST_ENABLE, HIGH);
        // PORT.A power enable
        pmic_.setBoostEnable(true);
        // charge enable
        pmic_.setChargeEnable(true);
        // LGS4056 charge status is active-low on M5IOE1 IO3 (CHG_STA).
        m5ioe1_err_t charge_state_error = M5IOE1_OK;
        ioe_.pinModeWithRes(IOE_PIN_CHARGE_STATE, INPUT, &charge_state_error);
        if (charge_state_error != M5IOE1_OK) {
            ESP_LOGE(TAG, "Failed to configure CHG_STA: %d", charge_state_error);
        }
        // LCD power enable
        ioe_.pinMode(IOE_PIN_LCD_POWER, OUTPUT);
        ioe_.setDriveMode(IOE_PIN_LCD_POWER, M5IOE1_DRIVE_PUSHPULL);
        ioe_.digitalWrite(IOE_PIN_LCD_POWER, HIGH);
        // LCD reset
        ioe_.pinMode(IOE_PIN_LCD_RESET, OUTPUT);
        ioe_.setDriveMode(IOE_PIN_LCD_RESET, M5IOE1_DRIVE_PUSHPULL);
        ioe_.digitalWrite(IOE_PIN_LCD_RESET, LOW);
        vTaskDelay(pdMS_TO_TICKS(10));
        ioe_.digitalWrite(IOE_PIN_LCD_RESET, HIGH);
        vTaskDelay(pdMS_TO_TICKS(20));
        // CODEC power enable
        ioe_.pinMode(IOE_PIN_CODEC_POWER, OUTPUT);
        ioe_.setDriveMode(IOE_PIN_CODEC_POWER, M5IOE1_DRIVE_PUSHPULL);
        ioe_.digitalWrite(IOE_PIN_CODEC_POWER, HIGH);
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    void InitializeBacklight() {
        ioe_.pinMode(IOE_PIN_BACKLIGHT, OUTPUT);
        ioe_.setDriveMode(IOE_PIN_BACKLIGHT, M5IOE1_DRIVE_PUSHPULL);
        ioe_.setPwmFrequency(1000);
        ioe_.setPwmDuty(M5IOE1_PWM_CH3, 0, false, true);
        backlight_ = new ChainCaptainBacklight(ioe_);
        backlight_->RestoreBrightness();
    }

    void InitializePowerSaveTimer() {
        power_save_timer_ = new PowerSaveTimer(-1, 30, 3600, 300);
        power_save_timer_->OnEnterSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(true);
            GetBacklight()->SetBrightness(10);
        });
        power_save_timer_->OnScreenOffRequest([this]() {
            GetBacklight()->SetBrightness(0);
        });
        power_save_timer_->OnScreenOnRequest([this]() {
            GetBacklight()->RestoreBrightness();
        });
        power_save_timer_->OnExitSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(false);
            GetBacklight()->RestoreBrightness();
        });
        power_save_timer_->OnShutdownRequest([this]() {
            pmic_.shutdown();
        });
        // Enable only after a successful battery read supplies charging state.
        int level = 0;
        bool charging = false;
        bool discharging = false;
        GetBatteryLevel(level, charging, discharging);
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeLcdDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
        gc9a01_vendor_config_t vendor_config = {
            .init_cmds = kJd9853aInitCommands,
            .init_cmds_size = sizeof(kJd9853aInitCommands) / sizeof(kJd9853aInitCommands[0]),
        };
        panel_config.vendor_config = &vendor_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_gc9a01(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);
        esp_lcd_panel_init(panel);
        esp_lcd_panel_set_gap(panel, DISPLAY_PANEL_GAP_X, DISPLAY_PANEL_GAP_Y);
        esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);

        display_ = new SpiLcdDisplay(panel_io, panel,
                                     DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
                                     DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
    }

    void InitializeButtons() {
        boot_button_.BindSystemActions();
        boot_button_.OnPressDown([this]() { power_save_timer_->WakeUp(); });

        auto adjust_volume = [this](int delta) {
            power_save_timer_->WakeUp();
            auto* codec = GetAudioCodec();
            int volume = codec->output_volume() + delta;
            volume = std::clamp(volume, 0, 100);
            codec->SetOutputVolume(volume);
            GetDisplay()->ShowNotification(std::string(Lang::Strings::VOLUME) + ":" + std::to_string(volume) + "%");
        };

        volume_down_button_.OnPressDown([adjust_volume]() { adjust_volume(-10); });
        volume_down_button_.OnLongPressRepeat([adjust_volume]() { adjust_volume(-10); });
        volume_up_button_.OnPressDown([adjust_volume]() { adjust_volume(10); });
        volume_up_button_.OnLongPressRepeat([adjust_volume]() { adjust_volume(10); });
    }

public:
    M5StackChainCaptainBoard()
        : boot_button_(USER_BUTTON_GPIO),
          volume_up_button_(VOLUME_UP_BUTTON_GPIO),
          volume_down_button_(VOLUME_DOWN_BUTTON_GPIO),
          display_(nullptr),
          i2c_bus_(nullptr) {
        InitializeI2c();
        InitializeSpi();
        InitializeLcdDisplay();
        InitializeBacklight();
        InitializePowerSaveTimer();
        InitializeButtons();
        bsp_audio_set_pa_mode(BSP_PA_MODE_4);
    }

    virtual AudioCodec* GetAudioCodec() override {
        static Es8311AudioCodec audio_codec(
            i2c_bus_,
            I2C_NUM_0,
            AUDIO_INPUT_SAMPLE_RATE,
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK,
            AUDIO_I2S_GPIO_BCLK,
            AUDIO_I2S_GPIO_WS,
            AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_GPIO_PA,
            AUDIO_CODEC_ES8311_ADDR,
            false);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    Backlight* GetBacklight() override {
        return backlight_;
    }

    void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (power_save_timer_ != nullptr && level != PowerSaveLevel::LOW_POWER) {
            power_save_timer_->WakeUp();
        }
        WifiBoard::SetPowerSaveLevel(level);
    }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        uint16_t voltage_mv = 0;
        if (pmic_.readVbat(&voltage_mv) != M5PM1_OK) {
            if (power_save_timer_ != nullptr) power_save_timer_->SetEnabled(false);
            return false;
        }

        m5ioe1_err_t charge_state_error = M5IOE1_OK;
        const int charge_state = ioe_.digitalReadWithRes(IOE_PIN_CHARGE_STATE, &charge_state_error);
        if (charge_state_error != M5IOE1_OK || (charge_state != LOW && charge_state != HIGH)) {
            if (power_save_timer_ != nullptr) power_save_timer_->SetEnabled(false);
            return false;
        }
        charging = charge_state == LOW;
        discharging = !charging;
        if (power_save_timer_ != nullptr) {
            power_save_timer_->SetCharging(charging);
            power_save_timer_->SetEnabled(true);
        }
        const int BATTERY_MIN_VOLTAGE = 3000;
        const int BATTERY_MAX_VOLTAGE = 4200;
        if (voltage_mv < BATTERY_MIN_VOLTAGE) {
            level = 0;
        } else if (voltage_mv > BATTERY_MAX_VOLTAGE) {
            level = 100;
        } else {
            level = ((voltage_mv - BATTERY_MIN_VOLTAGE) * 100) / (BATTERY_MAX_VOLTAGE - BATTERY_MIN_VOLTAGE);
        }
        return true;
    }
};

DECLARE_BOARD(M5StackChainCaptainBoard);
