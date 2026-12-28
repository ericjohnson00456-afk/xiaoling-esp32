#include "st7735_panel.h"

#include <esp_check.h>
#include <esp_lcd_panel_interface.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdlib>

namespace {

constexpr char kTag[] = "XiaomiaoSt7735";

constexpr int kNativeWidth = 128;
constexpr int kNativeHeight = 160;

constexpr uint8_t kCmdSwreset = 0x01;
constexpr uint8_t kCmdSleepIn = 0x10;
constexpr uint8_t kCmdSleepOut = 0x11;
constexpr uint8_t kCmdNoron = 0x13;
constexpr uint8_t kCmdInvOff = 0x20;
constexpr uint8_t kCmdInvOn = 0x21;
constexpr uint8_t kCmdDisplayOff = 0x28;
constexpr uint8_t kCmdDisplayOn = 0x29;
constexpr uint8_t kCmdColumnSet = 0x2A;
constexpr uint8_t kCmdRowSet = 0x2B;
constexpr uint8_t kCmdMemoryWrite = 0x2C;
constexpr uint8_t kCmdMadctl = 0x36;
constexpr uint8_t kCmdColmod = 0x3A;
constexpr uint8_t kCmdFrmctr1 = 0xB1;
constexpr uint8_t kCmdFrmctr2 = 0xB2;
constexpr uint8_t kCmdFrmctr3 = 0xB3;
constexpr uint8_t kCmdInvctr = 0xB4;
constexpr uint8_t kCmdPwctr1 = 0xC0;
constexpr uint8_t kCmdPwctr2 = 0xC1;
constexpr uint8_t kCmdPwctr3 = 0xC2;
constexpr uint8_t kCmdPwctr4 = 0xC3;
constexpr uint8_t kCmdPwctr5 = 0xC4;
constexpr uint8_t kCmdVmctr1 = 0xC5;
constexpr uint8_t kCmdGmctrp1 = 0xE0;
constexpr uint8_t kCmdGmctrn1 = 0xE1;

constexpr uint8_t kMadctlMy = 0x80;
constexpr uint8_t kMadctlMx = 0x40;
constexpr uint8_t kMadctlMv = 0x20;
constexpr uint8_t kMadctlRgb = 0x00;
constexpr uint8_t kMadctlBgr = 0x08;

struct XiaomiaoSt7735Panel {
    esp_lcd_panel_t base;
    esp_lcd_panel_io_handle_t io;
    bool mirror_x;
    bool mirror_y;
    bool swap_xy;
    bool invert_color;
    bool rgb_order_bgr;
    int x_gap;
    int y_gap;
};

XiaomiaoSt7735Panel* PanelFromHandle(esp_lcd_panel_t* panel) {
    return reinterpret_cast<XiaomiaoSt7735Panel*>(panel);
}

esp_err_t TxCommand(esp_lcd_panel_io_handle_t io, int cmd,
                    const void* param = nullptr, size_t len = 0) {
    return esp_lcd_panel_io_tx_param(io, cmd, param, len);
}

void DelayMs(uint32_t ms) {
    if (ms != 0) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

esp_err_t SendMadctl(XiaomiaoSt7735Panel* panel) {
    uint8_t value = panel->rgb_order_bgr ? kMadctlBgr : kMadctlRgb;
    if (panel->mirror_y) value |= kMadctlMy;
    if (panel->mirror_x) value |= kMadctlMx;
    if (panel->swap_xy) value |= kMadctlMv;
    return TxCommand(panel->io, kCmdMadctl, &value, sizeof(value));
}

esp_err_t PanelReset(esp_lcd_panel_t* panel) {
    auto* self = PanelFromHandle(panel);
    ESP_RETURN_ON_FALSE(self != nullptr && self->io != nullptr,
                        ESP_ERR_INVALID_ARG, kTag, "invalid panel");
    return ESP_OK;
}

esp_err_t PanelInit(esp_lcd_panel_t* panel) {
    auto* self = PanelFromHandle(panel);
    ESP_RETURN_ON_FALSE(self != nullptr && self->io != nullptr,
                        ESP_ERR_INVALID_ARG, kTag, "invalid panel");
    auto io = self->io;

    const uint8_t frmctr[] = {0x01, 0x2C, 0x2D};
    const uint8_t frmctr3[] = {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D};
    const uint8_t invctr = 0x07;
    const uint8_t pwctr1[] = {0xA2, 0x02, 0x84};
    const uint8_t pwctr2 = 0xC5;
    const uint8_t pwctr3[] = {0x0A, 0x00};
    const uint8_t pwctr4[] = {0x8A, 0x2A};
    const uint8_t pwctr5[] = {0x8A, 0xEE};
    const uint8_t vmctr1 = 0x0E;
    const uint8_t madctl_d = kMadctlMx | kMadctlMy | kMadctlRgb;
    const uint8_t colmod = 0x05;
    const uint8_t caset[] = {0, 0, 0, kNativeWidth - 1};
    const uint8_t raset[] = {0, 0, 0, kNativeHeight - 1};
    const uint8_t gp[] = {0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D,
                          0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10};
    const uint8_t gn[] = {0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D,
                          0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10};

    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdDisplayOff), kTag, "display off");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdSwreset), kTag, "swreset");
    DelayMs(150);
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdSleepOut), kTag, "sleep out");
    DelayMs(500);
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdFrmctr1, frmctr, sizeof(frmctr)), kTag, "frmctr1");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdFrmctr2, frmctr, sizeof(frmctr)), kTag, "frmctr2");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdFrmctr3, frmctr3, sizeof(frmctr3)), kTag, "frmctr3");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdInvctr, &invctr, sizeof(invctr)), kTag, "invctr");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdPwctr1, pwctr1, sizeof(pwctr1)), kTag, "pwctr1");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdPwctr2, &pwctr2, sizeof(pwctr2)), kTag, "pwctr2");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdPwctr3, pwctr3, sizeof(pwctr3)), kTag, "pwctr3");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdPwctr4, pwctr4, sizeof(pwctr4)), kTag, "pwctr4");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdPwctr5, pwctr5, sizeof(pwctr5)), kTag, "pwctr5");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdVmctr1, &vmctr1, sizeof(vmctr1)), kTag, "vmctr1");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdInvOff), kTag, "inv off");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdMadctl, &madctl_d, sizeof(madctl_d)), kTag, "madctl");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdColmod, &colmod, sizeof(colmod)), kTag, "colmod");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdColumnSet, caset, sizeof(caset)), kTag, "caset");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdRowSet, raset, sizeof(raset)), kTag, "raset");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdGmctrp1, gp, sizeof(gp)), kTag, "gmctrp1");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdGmctrn1, gn, sizeof(gn)), kTag, "gmctrn1");
    ESP_RETURN_ON_ERROR(TxCommand(io, kCmdNoron), kTag, "noron");
    DelayMs(10);

    self->mirror_x = true;
    self->mirror_y = false;
    self->swap_xy = true;
    self->invert_color = false;
    self->rgb_order_bgr = false;
    self->x_gap = 0;
    self->y_gap = 0;
    return SendMadctl(self);
}

esp_err_t PanelDel(esp_lcd_panel_t* panel) {
    std::free(PanelFromHandle(panel));
    return ESP_OK;
}

esp_err_t PanelDrawBitmap(esp_lcd_panel_t* panel, int x_start, int y_start,
                          int x_end, int y_end, const void* color_data) {
    auto* self = PanelFromHandle(panel);
    ESP_RETURN_ON_FALSE(self != nullptr && self->io != nullptr && color_data != nullptr,
                        ESP_ERR_INVALID_ARG, kTag, "invalid draw arguments");

    int x1 = x_start + self->x_gap;
    int x2 = x_end - 1 + self->x_gap;
    int y1 = y_start + self->y_gap;
    int y2 = y_end - 1 + self->y_gap;
    const uint8_t caset[] = {
        static_cast<uint8_t>((x1 >> 8) & 0xFF), static_cast<uint8_t>(x1 & 0xFF),
        static_cast<uint8_t>((x2 >> 8) & 0xFF), static_cast<uint8_t>(x2 & 0xFF)};
    const uint8_t raset[] = {
        static_cast<uint8_t>((y1 >> 8) & 0xFF), static_cast<uint8_t>(y1 & 0xFF),
        static_cast<uint8_t>((y2 >> 8) & 0xFF), static_cast<uint8_t>(y2 & 0xFF)};

    ESP_RETURN_ON_ERROR(TxCommand(self->io, kCmdColumnSet, caset, sizeof(caset)),
                        kTag, "set columns");
    ESP_RETURN_ON_ERROR(TxCommand(self->io, kCmdRowSet, raset, sizeof(raset)),
                        kTag, "set rows");
    const size_t bytes = static_cast<size_t>(x_end - x_start) *
                         static_cast<size_t>(y_end - y_start) * sizeof(uint16_t);
    return esp_lcd_panel_io_tx_color(self->io, kCmdMemoryWrite, color_data, bytes);
}

esp_err_t PanelMirror(esp_lcd_panel_t* panel, bool x_axis, bool y_axis) {
    auto* self = PanelFromHandle(panel);
    self->mirror_x = x_axis;
    self->mirror_y = y_axis;
    return SendMadctl(self);
}

esp_err_t PanelSwapXY(esp_lcd_panel_t* panel, bool swap_axes) {
    auto* self = PanelFromHandle(panel);
    self->swap_xy = swap_axes;
    return SendMadctl(self);
}

esp_err_t PanelSetGap(esp_lcd_panel_t* panel, int x_gap, int y_gap) {
    auto* self = PanelFromHandle(panel);
    self->x_gap = x_gap;
    self->y_gap = y_gap;
    return ESP_OK;
}

esp_err_t PanelInvertColor(esp_lcd_panel_t* panel, bool invert_color_data) {
    auto* self = PanelFromHandle(panel);
    self->invert_color = invert_color_data;
    const esp_err_t err = TxCommand(self->io,
                                    invert_color_data ? kCmdInvOn : kCmdInvOff);
    if (err == ESP_OK) {
        DelayMs(20);
    }
    return err;
}

esp_err_t PanelDispOnOff(esp_lcd_panel_t* panel, bool on_off) {
    auto* self = PanelFromHandle(panel);
    const esp_err_t err = TxCommand(self->io,
                                    on_off ? kCmdDisplayOn : kCmdDisplayOff);
    if (err == ESP_OK && on_off) {
        DelayMs(20);
    }
    return err;
}

esp_err_t PanelDispSleep(esp_lcd_panel_t* panel, bool sleep) {
    auto* self = PanelFromHandle(panel);
    const esp_err_t err = TxCommand(self->io,
                                    sleep ? kCmdSleepIn : kCmdSleepOut);
    if (err == ESP_OK) {
        DelayMs(sleep ? 5 : 120);
    }
    return err;
}

}  // namespace

esp_err_t esp_lcd_new_panel_xiaomiao_st7735(
    esp_lcd_panel_io_handle_t io, int width, int height,
    esp_lcd_panel_handle_t* ret_panel) {
    ESP_RETURN_ON_FALSE(io != nullptr && ret_panel != nullptr,
                        ESP_ERR_INVALID_ARG, kTag, "invalid arguments");
    ESP_RETURN_ON_FALSE(width == 160 && height == 128,
                        ESP_ERR_INVALID_ARG, kTag, "expected 160x128 panel");

    auto* panel = static_cast<XiaomiaoSt7735Panel*>(
        std::calloc(1, sizeof(XiaomiaoSt7735Panel)));
    ESP_RETURN_ON_FALSE(panel != nullptr, ESP_ERR_NO_MEM, kTag, "no memory");

    panel->io = io;
    panel->base.reset = PanelReset;
    panel->base.init = PanelInit;
    panel->base.del = PanelDel;
    panel->base.draw_bitmap = PanelDrawBitmap;
    panel->base.draw_bitmap_2d = nullptr;
    panel->base.mirror = PanelMirror;
    panel->base.swap_xy = PanelSwapXY;
    panel->base.set_gap = PanelSetGap;
    panel->base.invert_color = PanelInvertColor;
    panel->base.disp_on_off = PanelDispOnOff;
    panel->base.disp_sleep = PanelDispSleep;
    panel->base.set_brightness = nullptr;
    panel->base.user_data = panel;

    *ret_panel = &panel->base;
    return ESP_OK;
}
