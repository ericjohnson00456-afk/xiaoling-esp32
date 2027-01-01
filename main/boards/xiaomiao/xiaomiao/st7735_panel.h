#pragma once

#include <esp_err.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>

esp_err_t esp_lcd_new_panel_xiaomiao_st7735(
    esp_lcd_panel_io_handle_t io, int width, int height,
    esp_lcd_panel_handle_t* ret_panel);
