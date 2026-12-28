#pragma once

#include "config.h"
#include "display/lcd_display.h"

class XiaomiaoDisplay : public SpiLcdDisplay {
public:
    XiaomiaoDisplay(esp_lcd_panel_io_handle_t panel_io,
                    esp_lcd_panel_handle_t panel,
                    int width, int height, int offset_x, int offset_y,
                    bool mirror_x, bool mirror_y, bool swap_xy)
        : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y,
                        mirror_x, mirror_y, swap_xy) {}

    DisplayLayout GetLayout() const override {
        return {
            .status_bar_width = 0,
            .status_bar_top_offset = 0,
            .chat_bar_width = DISPLAY_CHAT_BAR_WIDTH,
            .chat_bar_bottom_offset = 4,
            .qrcode_size = DISPLAY_QRCODE_SIZE,
            .emoji_scale = DISPLAY_EMOJI_SCALE,
            .image_scale = DISPLAY_IMAGE_SCALE,
        };
    }
};
