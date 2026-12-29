#pragma once

#include "esp32_camera.h"

// SCCB 复用板上已初始化的 I2C 总线，避免与音频、触摸驱动重复创建总线。
inline Esp32Camera* CreateDvpCamera(i2c_master_bus_handle_t bus,
                                    const esp_cam_ctlr_dvp_pin_config_t& pins,
                                    gpio_num_t reset, gpio_num_t pwdn, uint32_t xclk_hz) {
    esp_video_init_dvp_config_t dvp = {
        .sccb_config = {
            .init_sccb = false,
            .i2c_handle = bus,
            .freq = 100000,
        },
        .reset_pin = reset,
        .pwdn_pin = pwdn,
        .dvp_pin = pins,
        .xclk_freq = xclk_hz,
    };
    esp_video_init_config_t video = {.dvp = &dvp};
    return new Esp32Camera(video);
}
