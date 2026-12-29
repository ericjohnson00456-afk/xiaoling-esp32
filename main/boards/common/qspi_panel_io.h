#pragma once

#include <esp_lcd_io_spi.h>

// SH8601、CO5300 和 ST77922 使用相同的四线命令格式，QSPI 不使用独立 DC 引脚。
inline esp_lcd_panel_io_spi_config_t MakeQspiPanelIoConfig(gpio_num_t cs) {
    return {
        .cs_gpio_num = cs,
        .dc_gpio_num = GPIO_NUM_NC,
        .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 32,
        .lcd_param_bits = 8,
        .flags = {.quad_mode = true},
    };
}
