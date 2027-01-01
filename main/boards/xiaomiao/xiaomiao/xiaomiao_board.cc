#include "wifi_board.h"
#include "codecs/dummy_audio_codec.h"
#include "application.h"
#include "board.h"
#include "button.h"
#include "config.h"
#include "st7735_panel.h"
#include "xiaomiao_display.h"
#include "ui/screens/terminal/terminal_presenter.h"

#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>
#include <driver/spi_common.h>

#define TAG "XIAOMIAO"

class XiaomiaoBoard : public WifiBoard {
private:
    Button up_button_;
    Button down_button_;
    Button left_button_;
    Button right_button_;
    Button a_button_;
    Button b_button_;
    XiaomiaoDisplay* display_ = nullptr;

    static button_handle_t CreateButton(gpio_num_t gpio) {
        button_config_t button_config = {
            .long_press_time = 2000,
            .short_press_time = 0,
        };
        button_gpio_config_t gpio_config = {
            .gpio_num = gpio,
            .active_level = 0,
            .enable_power_save = false,
            .disable_pull = gpio == GPIO_NUM_34 || gpio == GPIO_NUM_35,
        };
        button_handle_t handle = nullptr;
        ESP_ERROR_CHECK(iot_button_new_gpio_device(&button_config, &gpio_config, &handle));
        return handle;
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_SPI_MOSI_PIN;
        buscfg.miso_io_num = DISPLAY_SPI_MISO_PIN;
        buscfg.sclk_io_num = DISPLAY_SPI_SCLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_SPI_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = 0;
        io_config.pclk_hz = DISPLAY_SPI_SCLK_HZ;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io));

        ESP_ERROR_CHECK(esp_lcd_new_panel_xiaomiao_st7735(
            panel_io, DISPLAY_WIDTH, DISPLAY_HEIGHT, &panel));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR));
        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y));

        display_ = new XiaomiaoDisplay(
            panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT,
            DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
    }

    void InitializeButtons() {
        up_button_.SetMiniapp("up", "上键");
        down_button_.SetMiniapp("down", "下键");
        left_button_.SetMiniapp("left", "左键");
        right_button_.SetMiniapp("right", "右键");
        b_button_.SetMiniapp("b", "B 键");
        a_button_.SetMiniapp("function", "A 键", true);
        if (IsNonVoiceTerminal()) {
            up_button_.OnClick([]() { TerminalPresenter::HandleKey("up"); });
            down_button_.OnClick([]() { TerminalPresenter::HandleKey("down"); });
            left_button_.OnClick([]() { TerminalPresenter::HandleKey("left"); });
            right_button_.OnClick([]() { TerminalPresenter::HandleKey("right"); });
            a_button_.OnClick([]() { TerminalPresenter::HandleKey("confirm"); });
            b_button_.OnClick([]() { TerminalPresenter::HandleKey("back"); });
            return;
        }
        b_button_.OnClick([]() {
            Application::GetInstance().HandleButtonClick(1);
        });
        a_button_.BindSystemActions();
    }

public:
    XiaomiaoBoard()
        : up_button_(CreateButton(XIAOMIAO_BUTTON_UP_GPIO)),
          down_button_(CreateButton(XIAOMIAO_BUTTON_DOWN_GPIO)),
          left_button_(CreateButton(XIAOMIAO_BUTTON_LEFT_GPIO)),
          right_button_(CreateButton(XIAOMIAO_BUTTON_RIGHT_GPIO)),
          a_button_(CreateButton(XIAOMIAO_BUTTON_A_GPIO)),
          b_button_(CreateButton(XIAOMIAO_BUTTON_B_GPIO)) {
        ESP_LOGI(TAG, "Initializing Xiaomiao board");
        InitializeSpi();
        InitializeDisplay();
        InitializeButtons();
    }

    bool IsNonVoiceTerminal() const override { return true; }

    virtual AudioCodec* GetAudioCodec() override {
        static DummyAudioCodec audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual bool HasAudioOutput() override {
        return false;
    }

    virtual bool HasAudioInput() override {
        return false;
    }
};

DECLARE_BOARD(XiaomiaoBoard);
