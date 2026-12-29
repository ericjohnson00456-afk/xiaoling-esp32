#include "display/lcd_display.h"
#include "lvgl_theme.h"
#include "lvgl_theme_setup.h"
#include "ui/i18n/lang_config.h"

#include <vector>
#include <algorithm>
#include <font_awesome.h>
#include <esp_log.h>
#include <esp_err.h>
#include <esp_lvgl_port.h>
#include <esp_psram.h>
#include <cstring>

#include "board.h"
#include "system/device_status.h"
#include "ui/ui_manager.h"
#include "system/spi_bus_arbiter.h"
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
#include "xiaoling/session/session_core.h"
#endif

#define TAG "LcdDisplay"

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
static constexpr uint32_t kOneShotEmotionDurationMs = 3000;
#endif

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
static std::map<std::string, std::string> xl_emoji_mappings {
    // voiceassistant_2 的 emoji.json 使用中文动画名称，服务端仍可能发送英文情绪名。
    {"neutral",     "neutral"       },
    {"wakeup",      "聆听"           },
    {"speaking",    "说话"           },
    {"happy",       "开心"           },
    {"laughing",    "大笑"           },
    {"funny",       "等待"           },
    {"sad",         "伤心"           },
    {"angry",       "生气"           },
    {"crying",      "伤心"           },
    {"loving",      "撒娇"           },
    {"embarrassed", "开心"           },
    {"surprised",   "开心"           },
    {"shocked",     "生气"           },
    {"thinking",    "等待"           },
    {"winking",     "开心"           },
    {"cool",        "开心"           },
    {"relaxed",     "待机"           },
    {"delicious",   "开心"           },
    {"kissy",       "撒娇"           },
    {"confident",   "开心"           },
    {"sleepy",      "sleepy"         },
    {"silly",       "等待"           },
    {"confused",    "等待"           },
};
#endif // CONFIG_USE_XIAOLING_MESSAGE_STYLE

LcdDisplay::LcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width, int height)
    : panel_io_(panel_io), panel_(panel) {
    width_ = width;
    height_ = height;

    // 主题资源及用户主题选择属于 UI 层，display 仅保存当前主题指针。
    current_theme_ = InitializeAndGetLcdTheme();

#ifndef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    // Create a timer to hide the preview image
    esp_timer_create_args_t preview_timer_args = {
        .callback = [](void* arg) {
            LcdDisplay* display = static_cast<LcdDisplay*>(arg);
            display->SetPreviewImage(nullptr);
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "preview_timer",
        .skip_unhandled_events = false,
    };
    esp_timer_create(&preview_timer_args, &preview_timer_);
#endif // !CONFIG_USE_XIAOLING_MESSAGE_STYLE
}

SpiLcdDisplay::SpiLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                           int width, int height, int offset_x, int offset_y, bool mirror_x, bool mirror_y, bool swap_xy,
                           SpiBusArbiter* spi_bus_arbiter)
    : LcdDisplay(panel_io, panel, width, height),
      spi_bus_arbiter_(spi_bus_arbiter) {

    // Some panel init sequences already enable display output. Keep it off
    // until LVGL has submitted the complete first frame.
    const esp_err_t panel_off = esp_lcd_panel_disp_on_off(panel_, false);
    if (panel_off == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Panel does not support disp_on_off");
    } else {
        ESP_ERROR_CHECK(panel_off);
    }

#if CONFIG_SPIRAM
    // lv image cache, currently only PNG is supported
    size_t psram_size_mb = esp_psram_get_size() / 1024 / 1024;
    if (psram_size_mb >= 8) {
        lv_image_cache_resize(2 * 1024 * 1024, true);
        ESP_LOGI(TAG, "Use 2MB of PSRAM for image cache");
    } else if (psram_size_mb >= 2) {
        lv_image_cache_resize(512 * 1024, true);
        ESP_LOGI(TAG, "Use 512KB of PSRAM for image cache");
    }
#endif

    ESP_LOGI(TAG, "Initialize LVGL port");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    // S3 的 SPI LCD 与 TTS 解码同级轮转，仍低于 AFE/编码(8)和唤醒(9)。
#if CONFIG_IDF_TARGET_ESP32S3
    port_cfg.task_priority = 7;
#else
    port_cfg.task_priority = 8;
#endif
#if CONFIG_SPIRAM
    // LVGL task stack does not participate
    // in ISR/DMA work. Keep that stack out of scarce internal SRAM on boards
    // with PSRAM; boards built without PSRAM retain the component default.
    if (esp_psram_is_initialized()) {
        port_cfg.task_stack_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        ESP_LOGI(TAG, "LVGL task stack allocated from PSRAM: %d bytes",
                 port_cfg.task_stack);
    }
#endif
#if CONFIG_SOC_CPU_CORES_NUM > 1
    port_cfg.task_affinity = 1;
#endif
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));

    ESP_LOGI(TAG, "Adding LCD display");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = panel_io_,
        .panel_handle = panel_,
        .control_handle = nullptr,
        // S3 SPI LCD 将原来的 40 行拆成两块 20 行：DMA 发送上一块时绘制下一块，
        // RGB565 总计仍为 width*40*2 字节，不挤占更多音频/Wi-Fi 内存。
#if CONFIG_IDF_TARGET_ESP32S3
        .buffer_size = static_cast<uint32_t>(width_ * 20),
        .double_buffer = true,
#else
        .buffer_size = static_cast<uint32_t>(width_ * 40),
        .double_buffer = false,
#endif
        .trans_size = 0,
        .hres = static_cast<uint32_t>(width_),
        .vres = static_cast<uint32_t>(height_),
        .monochrome = false,
        .rotation = {
            .swap_xy = swap_xy,
            .mirror_x = mirror_x,
            .mirror_y = mirror_y,
        },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_dma = 1,
            .buff_spiram = 0,
            .sw_rotate = 0,
            .swap_bytes = 1,
            .full_refresh = 0,
            .direct_mode = 0,
        },
    };

    // add_disp starts refreshes as soon as it releases the port lock. Keep
    // callbacks, offsets and the initial UI atomic with respect to rendering.
    DisplayLockGuard setup_lock(this);
    ESP_ERROR_CHECK(setup_lock.locked() ? ESP_OK : ESP_FAIL);
    display_ = lvgl_port_add_disp(&display_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        return;
    }

#if CONFIG_IDF_TARGET_ESP32S3
    flush_ready_ = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(flush_ready_ != nullptr ? ESP_OK : ESP_ERR_NO_MEM);
    lv_display_set_user_data(display_, this);
    lv_display_set_flush_wait_cb(display_, BlockingFlushWait);
    lv_display_add_event_cb(display_, RefreshStatsEvent, LV_EVENT_RENDER_START, this);
    lv_display_add_event_cb(display_, RefreshStatsEvent, LV_EVENT_RENDER_READY, this);
    lv_display_add_event_cb(display_, RefreshStatsEvent, LV_EVENT_FLUSH_WAIT_START, this);
    lv_display_add_event_cb(display_, RefreshStatsEvent, LV_EVENT_FLUSH_WAIT_FINISH, this);
#endif

    if (spi_bus_arbiter_ != nullptr || flush_ready_ != nullptr) {
        const esp_lcd_panel_io_callbacks_t callbacks = {
            .on_color_trans_done = SharedBusFlushDone,
        };
        ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(
            panel_io_, &callbacks, this));
    }
    if (spi_bus_arbiter_ != nullptr) {
        lv_display_add_event_cb(display_, SharedBusFlushStart, LV_EVENT_FLUSH_START, this);
        ESP_LOGI(TAG, "SPI bus arbiter enabled");
    }
    if (flush_ready_ != nullptr) {
        ESP_LOGI(TAG, "S3 SPI 刷新流水线: priority=%d, buffers=2x20 rows, DMA wait=blocking",
                 port_cfg.task_priority);
    }

    if (offset_x != 0 || offset_y != 0) {
        lv_display_set_offset(display_, offset_x, offset_y);
    }

    SetupUI();

    lv_display_add_event_cb(display_, FirstFrameReady, LV_EVENT_REFR_READY, this);
    lv_obj_invalidate(lv_display_get_screen_active(display_));
}

void SpiLcdDisplay::FirstFrameReady(lv_event_t* event) {
    auto* owner = static_cast<SpiLcdDisplay*>(lv_event_get_user_data(event));
    if (owner == nullptr) {
        return;
    }
    // SPI/i80 parameter transactions drain queued pixel transfers before
    // sending the display-on command, including the final asynchronous flush.
    const esp_err_t err = esp_lcd_panel_disp_on_off(owner->panel_, true);
    if (err != ESP_ERR_NOT_SUPPORTED) {
        ESP_ERROR_CHECK(err);
    }
    lv_display_remove_event_cb_with_user_data(owner->display_, FirstFrameReady, owner);
    ESP_LOGI(TAG, "Turning display on after first frame");
}

void SpiLcdDisplay::BlockingFlushWait(lv_display_t* display) {
    auto* owner = static_cast<SpiLcdDisplay*>(lv_display_get_user_data(display));
    // 一次只允许一笔 DMA 在途。完成令牌即使先于等待到达，也会被本次等待取走。
    // LVGL 在本回调返回后清 flushing；ISR 不清它，避免就绪标志和令牌错代。
    const auto ready = xSemaphoreTake(owner->flush_ready_, portMAX_DELAY);
    configASSERT(ready == pdTRUE);
    (void)ready;
}

void SpiLcdDisplay::RefreshStatsEvent(lv_event_t* event) {
    auto* display = static_cast<SpiLcdDisplay*>(lv_event_get_user_data(event));
    auto& stats = display->refresh_stats_;
    const auto now = esp_timer_get_time();
    switch (lv_event_get_code(event)) {
        case LV_EVENT_RENDER_START: stats.BeginRender(now); break;
        case LV_EVENT_FLUSH_WAIT_START: stats.BeginFlushWait(now); break;
        case LV_EVENT_FLUSH_WAIT_FINISH: stats.EndFlushWait(now); break;
        case LV_EVENT_RENDER_READY: {
            stats.EndRender(now);
            DisplayRefreshStats::Report report;
            if (stats.TakeReport(now, report)) {
                ESP_LOGI(TAG, "渲染统计: state=%s, fps=%.1f, avg=%.1fms, max=%.1fms, gap_max=%.1fms, dma_wait=%.1fms/frame",
                         DeviceStatus::GetStateName(DeviceStatus::GetState()),
                         report.frames * 1e6 / report.interval_us,
                         report.render_us / (1000.0 * report.frames),
                         report.max_render_us / 1000.0, report.max_gap_us / 1000.0,
                         report.flush_wait_us / (1000.0 * report.frames));
            }
            break;
        }
        default: break;
    }
}

void SpiLcdDisplay::SharedBusFlushStart(lv_event_t* event) {
    auto* display = static_cast<SpiLcdDisplay*>(lv_event_get_user_data(event));
    configASSERT(display != nullptr);
    configASSERT(display->spi_bus_arbiter_ != nullptr);
    // 首个分段取得总线，后续分段沿用；最后一个分段 DMA 完成后才释放。
    if (!display->refresh_bus_locked_.exchange(true)) {
        const bool locked = display->spi_bus_arbiter_->LockDisplay();
        configASSERT(locked);
        (void)locked;
    }
    display->release_bus_on_flush_done_.store(
        lv_display_flush_is_last(display->display_));
}

bool SpiLcdDisplay::SharedBusFlushDone(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t* event_data,
    void* user_context) {
    (void)panel_io;
    (void)event_data;
    auto* display = static_cast<SpiLcdDisplay*>(user_context);
    configASSERT(display != nullptr);

    BaseType_t task_woken = pdFALSE;
    if (display->release_bus_on_flush_done_.exchange(false)) {
        display->refresh_bus_locked_.store(false);
        const bool unlocked =
            display->spi_bus_arbiter_->UnlockDisplayFromIsr(&task_woken);
        configASSERT(unlocked);
        (void)unlocked;
    }
    if (display->flush_ready_ != nullptr) {
        xSemaphoreGiveFromISR(display->flush_ready_, &task_woken);
    } else {
        lv_display_flush_ready(display->display_);
    }
    return task_woken == pdTRUE;
}


// RGB LCD implementation
RgbLcdDisplay::RgbLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                           int width, int height, int offset_x, int offset_y,
                           bool mirror_x, bool mirror_y, bool swap_xy)
    : LcdDisplay(panel_io, panel, width, height) {

    // draw white
    std::vector<uint16_t> buffer(width_, 0xFFFF);
    for (int y = 0; y < height_; y++) {
        esp_lcd_panel_draw_bitmap(panel_, 0, y, width_, y + 1, buffer.data());
    }

    ESP_LOGI(TAG, "Initialize LVGL port");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 8;
    port_cfg.timer_period_ms = 50;
    lvgl_port_init(&port_cfg);

    ESP_LOGI(TAG, "Adding LCD display");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = panel_io_,
        .panel_handle = panel_,
        .buffer_size = static_cast<uint32_t>(width_ * 20),
        .double_buffer = true,
        .hres = static_cast<uint32_t>(width_),
        .vres = static_cast<uint32_t>(height_),
        .rotation = {
            .swap_xy = swap_xy,
            .mirror_x = mirror_x,
            .mirror_y = mirror_y,
        },
        .flags = {
            .buff_dma = 1,
            .swap_bytes = 0,
            .full_refresh = 1,
            .direct_mode = 1,
        },
    };

    const lvgl_port_display_rgb_cfg_t rgb_cfg = {
        .flags = {
            .bb_mode = true,
            .avoid_tearing = true,
        }
    };

    display_ = lvgl_port_add_disp_rgb(&display_cfg, &rgb_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add RGB display");
        return;
    }

    if (offset_x != 0 || offset_y != 0) {
        lv_display_set_offset(display_, offset_x, offset_y);
    }

    SetupUI();
}

MipiLcdDisplay::MipiLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                            int width, int height,  int offset_x, int offset_y,
                            bool mirror_x, bool mirror_y, bool swap_xy)
    : LcdDisplay(panel_io, panel, width, height) {

    ESP_LOGI(TAG, "Initialize LVGL port");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 8;
    lvgl_port_init(&port_cfg);

    ESP_LOGI(TAG, "Adding LCD display");
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = panel_io,
        .panel_handle = panel,
        .control_handle = nullptr,
        .buffer_size = static_cast<uint32_t>(width_ * 50),
        .double_buffer = false,
        .hres = static_cast<uint32_t>(width_),
        .vres = static_cast<uint32_t>(height_),
        .monochrome = false,
        /* Rotation values must be same as used in esp_lcd for initial settings of the screen */
        .rotation = {
            .swap_xy = swap_xy,
            .mirror_x = mirror_x,
            .mirror_y = mirror_y,
        },
        .flags = {
            .buff_dma = true,
            .buff_spiram =false,
            .sw_rotate = true,
        },
    };

    const lvgl_port_display_dsi_cfg_t dpi_cfg = {
        .flags = {
            .avoid_tearing = false,
        }
    };
    display_ = lvgl_port_add_disp_dsi(&disp_cfg, &dpi_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        return;
    }

    if (offset_x != 0 || offset_y != 0) {
        lv_display_set_offset(display_, offset_x, offset_y);
    }

    SetupUI();
}

LcdDisplay::~LcdDisplay() {
    SetPreviewImage(nullptr);

    if (animation_player_) {
        animation_player_->Stop();
        animation_player_.reset();
    }

#ifndef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    if (preview_timer_ != nullptr) {
        esp_timer_stop(preview_timer_);
        esp_timer_delete(preview_timer_);
    }
#endif // !CONFIG_USE_XIAOLING_MESSAGE_STYLE

    if (preview_image_ != nullptr) {
        lv_obj_del(preview_image_);
    }
    if (chat_message_label_ != nullptr) {
        lv_obj_del(chat_message_label_);
    }
    if (emoji_label_ != nullptr) {
        lv_obj_del(emoji_label_);
    }
    if (emoji_image_ != nullptr) {
        lv_obj_del(emoji_image_);
    }
    if (emoji_box_ != nullptr) {
        lv_obj_del(emoji_box_);
    }
    if (content_ != nullptr) {
        lv_obj_del(content_);
    }
    if (bottom_bar_ != nullptr) {
        lv_obj_del(bottom_bar_);
    }
    if (status_bar_ != nullptr) {
        lv_obj_del(status_bar_);
    }
    if (top_bar_ != nullptr) {
        lv_obj_del(top_bar_);
    }
    if (side_bar_ != nullptr) {
        lv_obj_del(side_bar_);
    }
    if (container_ != nullptr) {
        lv_obj_del(container_);
    }
    if (display_ != nullptr) {
        lv_display_delete(display_);
    }

    if (panel_ != nullptr) {
        esp_lcd_panel_del(panel_);
    }
    if (panel_io_ != nullptr) {
        esp_lcd_panel_io_del(panel_io_);
    }
}

bool LcdDisplay::Lock(int timeout_ms) {
    return lvgl_port_lock(timeout_ms);
}

void LcdDisplay::SetUiAdapter(DisplayUiAdapter* adapter) {
    Display::SetUiAdapter(adapter);
    if (adapter == nullptr || container_ == nullptr) return;
    DisplayLockGuard lock(this);
    if (!lock.locked()) return;
    // The managed Home page replaces this bootstrap view. Retaining its
    // objects and animation keeps a second screen resident behind the UI.
    esp_timer_stop(notification_timer_);
#ifndef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    if (preview_timer_) esp_timer_stop(preview_timer_);
#endif
    animation_player_.reset();
    auto* screen = lv_display_get_screen_active(display_);
    if (status_bar_ && lv_obj_get_parent(status_bar_) == screen) lv_obj_delete(status_bar_);
    if (low_battery_popup_ && lv_obj_get_parent(low_battery_popup_) == screen) lv_obj_delete(low_battery_popup_);
    lv_obj_delete(container_);
    container_ = top_bar_ = status_bar_ = content_ = side_bar_ = bottom_bar_ = nullptr;
    preview_image_ = emoji_label_ = emoji_image_ = emoji_box_ = chat_message_label_ = nullptr;
    network_label_ = clock_label_ = status_label_ = notification_label_ = nullptr;
    mute_label_ = battery_label_ = low_battery_popup_ = low_battery_label_ = nullptr;
    preview_image_cached_.reset();
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    duplex_image_ = nullptr;
#endif
#ifdef CONFIG_LSPLATFORM
    activation_container_ = activation_qrcode_ = activation_message_ = nullptr;
    image_container_ = image_ = nullptr;
    activation_qrcode_cached_.reset();
    image_cached_.reset();
#endif
}

void LcdDisplay::Unlock() {
    lvgl_port_unlock();
}

#if CONFIG_USE_WECHAT_MESSAGE_STYLE
void LcdDisplay::SetupUI() {
    DisplayLockGuard lock(this);

    auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);
    auto text_font = lvgl_theme->text_font()->font();
    auto icon_font = lvgl_theme->icon_font()->font();
    auto large_icon_font = lvgl_theme->large_icon_font()->font();

    auto screen = lv_screen_active();
    lv_obj_set_style_text_font(screen, text_font, 0);
    lv_obj_set_style_text_color(screen, lvgl_theme->text_color(), 0);
    lv_obj_set_style_bg_color(screen, lvgl_theme->background_color(), 0);

    /* Container */
    container_ = lv_obj_create(screen);
    lv_obj_set_size(container_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_radius(container_, 0, 0);
    lv_obj_set_flex_flow(container_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(container_, 0, 0);
    lv_obj_set_style_border_width(container_, 0, 0);
    lv_obj_set_style_pad_row(container_, 0, 0);
    lv_obj_set_style_bg_color(container_, lvgl_theme->background_color(), 0);
    lv_obj_set_style_border_color(container_, lvgl_theme->border_color(), 0);

    /* Layer 1: Top bar - for status icons */
    top_bar_ = lv_obj_create(container_);
    lv_obj_set_size(top_bar_, LV_HOR_RES, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(top_bar_, 0, 0);
    lv_obj_set_style_bg_opa(top_bar_, LV_OPA_50, 0);  // 50% opacity background
    lv_obj_set_style_bg_color(top_bar_, lvgl_theme->background_color(), 0);
    lv_obj_set_style_border_width(top_bar_, 0, 0);
    lv_obj_set_style_pad_all(top_bar_, 0, 0);
    lv_obj_set_style_pad_top(top_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_bottom(top_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_left(top_bar_, lvgl_theme->spacing(4), 0);
    lv_obj_set_style_pad_right(top_bar_, lvgl_theme->spacing(4), 0);
    lv_obj_set_flex_flow(top_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_bar_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollbar_mode(top_bar_, LV_SCROLLBAR_MODE_OFF);

    // Left icon
    network_label_ = lv_label_create(top_bar_);
    lv_label_set_text(network_label_, "");
    lv_obj_set_style_text_font(network_label_, icon_font, 0);
    lv_obj_set_style_text_color(network_label_, lvgl_theme->text_color(), 0);

    // Right icons container
    lv_obj_t* right_icons = lv_obj_create(top_bar_);
    lv_obj_set_size(right_icons, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right_icons, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(right_icons, 0, 0);
    lv_obj_set_style_pad_all(right_icons, 0, 0);
    lv_obj_set_flex_flow(right_icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right_icons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    mute_label_ = lv_label_create(right_icons);
    lv_label_set_text(mute_label_, "");
    lv_obj_set_style_text_font(mute_label_, icon_font, 0);
    lv_obj_set_style_text_color(mute_label_, lvgl_theme->text_color(), 0);

    battery_label_ = lv_label_create(right_icons);
    lv_label_set_text(battery_label_, "");
    lv_obj_set_style_text_font(battery_label_, icon_font, 0);
    lv_obj_set_style_text_color(battery_label_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_margin_left(battery_label_, lvgl_theme->spacing(2), 0);

    /* Layer 2: Status bar - for center text labels */
    status_bar_ = lv_obj_create(screen);
    lv_obj_set_size(status_bar_, LV_HOR_RES, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(status_bar_, 0, 0);
    lv_obj_set_style_bg_opa(status_bar_, LV_OPA_TRANSP, 0);  // Transparent background
    lv_obj_set_style_border_width(status_bar_, 0, 0);
    lv_obj_set_style_pad_all(status_bar_, 0, 0);
    lv_obj_set_style_pad_top(status_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_bottom(status_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_scrollbar_mode(status_bar_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_layout(status_bar_, LV_LAYOUT_NONE, 0);  // Use absolute positioning
    lv_obj_align(status_bar_, LV_ALIGN_TOP_MID, 0, 0);

    notification_label_ = lv_label_create(status_bar_);
    lv_obj_set_width(notification_label_, LV_HOR_RES * 0.8);
    lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(notification_label_, lvgl_theme->text_color(), 0);
    lv_label_set_text(notification_label_, "");
    lv_obj_align(notification_label_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    status_label_ = lv_label_create(status_bar_);
    lv_obj_set_width(status_label_, LV_HOR_RES * 0.8);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label_, lvgl_theme->text_color(), 0);
    lv_label_set_text(status_label_, Lang::Strings::INITIALIZING);
    lv_obj_align(status_label_, LV_ALIGN_CENTER, 0, 0);

    /* Content - Chat area */
    content_ = lv_obj_create(container_);
    lv_obj_set_style_radius(content_, 0, 0);
    lv_obj_set_width(content_, LV_HOR_RES);
    lv_obj_set_flex_grow(content_, 1);
    lv_obj_set_style_pad_all(content_, lvgl_theme->spacing(4), 0);
    lv_obj_set_style_border_width(content_, 0, 0);
    lv_obj_set_style_bg_color(content_, lvgl_theme->chat_background_color(), 0); // Background for chat area

    // Enable scrolling for chat content
    lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(content_, LV_DIR_VER);

    // Create a flex container for chat messages
    lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(content_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(content_, lvgl_theme->spacing(4), 0); // Space between messages

    // We'll create chat messages dynamically in SetChatMessage
    chat_message_label_ = nullptr;

    low_battery_popup_ = lv_obj_create(screen);
    lv_obj_set_scrollbar_mode(low_battery_popup_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(low_battery_popup_, LV_HOR_RES * 0.9, text_font->line_height * 2);
    lv_obj_align(low_battery_popup_, LV_ALIGN_BOTTOM_MID, 0, -lvgl_theme->spacing(4));
    lv_obj_set_style_bg_color(low_battery_popup_, lvgl_theme->low_battery_color(), 0);
    lv_obj_set_style_radius(low_battery_popup_, lvgl_theme->spacing(4), 0);
    low_battery_label_ = lv_label_create(low_battery_popup_);
    lv_label_set_text(low_battery_label_, Lang::Strings::BATTERY_NEED_CHARGE);
    lv_obj_set_style_text_color(low_battery_label_, lv_color_white(), 0);
    lv_obj_center(low_battery_label_);
    lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);

    emoji_image_ = lv_img_create(screen);
    lv_obj_align(emoji_image_, LV_ALIGN_TOP_MID, 0, text_font->line_height + lvgl_theme->spacing(8));

    // Display AI logo while booting
    emoji_label_ = lv_label_create(screen);
    lv_obj_center(emoji_label_);
    lv_obj_set_style_text_font(emoji_label_, large_icon_font, 0);
    lv_obj_set_style_text_color(emoji_label_, lvgl_theme->text_color(), 0);
    lv_label_set_text(emoji_label_, FONT_AWESOME_MICROCHIP_AI);

#ifdef CONFIG_LSPLATFORM
    SetupActivationUI();
    SetupImageUI();
#endif // CONFIG_LSPLATFORM
}
#if CONFIG_IDF_TARGET_ESP32P4
#define  MAX_MESSAGES 40
#else
#define  MAX_MESSAGES 20
#endif
void LcdDisplay::SetChatMessage(const char* role, const char* content) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleChatMessage(role, content)) {
        return;
    }
    DisplayLockGuard lock(this);
    if (content_ == nullptr) {
        return;
    }

    // Check if message count exceeds limit
    uint32_t child_count = lv_obj_get_child_cnt(content_);
    if (child_count >= MAX_MESSAGES) {
        // Delete the oldest message (first child object)
        lv_obj_t* first_child = lv_obj_get_child(content_, 0);
        lv_obj_t* last_child = lv_obj_get_child(content_, child_count - 1);
        if (first_child != nullptr) {
            lv_obj_del(first_child);
        }
        // Scroll to the last message immediately
        if (last_child != nullptr) {
            lv_obj_scroll_to_view_recursive(last_child, LV_ANIM_OFF);
        }
    }

    // Collapse system messages (if it's a system message, check if the last message is also a system message)
    if (strcmp(role, "system") == 0) {
        if (child_count > 0) {
            // Get the last message container
            lv_obj_t* last_container = lv_obj_get_child(content_, child_count - 1);
            if (last_container != nullptr && lv_obj_get_child_cnt(last_container) > 0) {
                // Get the bubble inside the container
                lv_obj_t* last_bubble = lv_obj_get_child(last_container, 0);
                if (last_bubble != nullptr) {
                    // Check if bubble type is system message
                    void* bubble_type_ptr = lv_obj_get_user_data(last_bubble);
                    if (bubble_type_ptr != nullptr && strcmp((const char*)bubble_type_ptr, "system") == 0) {
                        // If the last message is also a system message, delete it
                        lv_obj_del(last_container);
                    }
                }
            }
        }
    } else {
        // Hide the centered AI logo
        lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    }

    // Avoid empty message boxes
    if(strlen(content) == 0) {
        return;
    }

    auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);
    auto text_font = lvgl_theme->text_font()->font();

    // Create a message bubble
    lv_obj_t* msg_bubble = lv_obj_create(content_);
    lv_obj_set_style_radius(msg_bubble, 8, 0);
    lv_obj_set_scrollbar_mode(msg_bubble, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_border_width(msg_bubble, 0, 0);
    lv_obj_set_style_pad_all(msg_bubble, lvgl_theme->spacing(4), 0);

    // Create the message text
    lv_obj_t* msg_text = lv_label_create(msg_bubble);
    lv_label_set_text(msg_text, content);

    // Calculate actual text width
    lv_coord_t text_width = lv_txt_get_width(content, strlen(content), text_font, 0);

    // Calculate bubble width
    lv_coord_t max_width = LV_HOR_RES * 85 / 100 - 16;  // 85% of screen width
    lv_coord_t min_width = 20;
    lv_coord_t bubble_width;

    // Ensure text width is not less than minimum width
    if (text_width < min_width) {
        text_width = min_width;
    }

    // If text width is less than max width, use text width
    if (text_width < max_width) {
        bubble_width = text_width;
    } else {
        bubble_width = max_width;
    }

    // Set message text width
    lv_obj_set_width(msg_text, bubble_width);  // Subtract padding
    lv_label_set_long_mode(msg_text, LV_LABEL_LONG_WRAP);

    // Set bubble width
    lv_obj_set_width(msg_bubble, bubble_width);
    lv_obj_set_height(msg_bubble, LV_SIZE_CONTENT);

    // Set alignment and style based on message role
    if (strcmp(role, "user") == 0) {
        // User messages are right-aligned with green background
        lv_obj_set_style_bg_color(msg_bubble, lvgl_theme->user_bubble_color(), 0);
        lv_obj_set_style_bg_opa(msg_bubble, LV_OPA_70, 0);
        // Set text color for contrast
        lv_obj_set_style_text_color(msg_text, lvgl_theme->text_color(), 0);

        // Set custom attribute to mark bubble type
        lv_obj_set_user_data(msg_bubble, (void*)"user");

        // Set appropriate width for content
        lv_obj_set_width(msg_bubble, LV_SIZE_CONTENT);
        lv_obj_set_height(msg_bubble, LV_SIZE_CONTENT);

        // Don't grow
        lv_obj_set_style_flex_grow(msg_bubble, 0, 0);
    } else if (strcmp(role, "assistant") == 0) {
        // Assistant messages are left-aligned with white background
        lv_obj_set_style_bg_color(msg_bubble, lvgl_theme->assistant_bubble_color(), 0);
        lv_obj_set_style_bg_opa(msg_bubble, LV_OPA_70, 0);
        // Set text color for contrast
        lv_obj_set_style_text_color(msg_text, lvgl_theme->text_color(), 0);

        // Set custom attribute to mark bubble type
        lv_obj_set_user_data(msg_bubble, (void*)"assistant");

        // Set appropriate width for content
        lv_obj_set_width(msg_bubble, LV_SIZE_CONTENT);
        lv_obj_set_height(msg_bubble, LV_SIZE_CONTENT);

        // Don't grow
        lv_obj_set_style_flex_grow(msg_bubble, 0, 0);
    } else if (strcmp(role, "system") == 0) {
        // System messages are center-aligned with light gray background
        lv_obj_set_style_bg_color(msg_bubble, lvgl_theme->system_bubble_color(), 0);
        lv_obj_set_style_bg_opa(msg_bubble, LV_OPA_70, 0);
        // Set text color for contrast
        lv_obj_set_style_text_color(msg_text, lvgl_theme->system_text_color(), 0);

        // Set custom attribute to mark bubble type
        lv_obj_set_user_data(msg_bubble, (void*)"system");

        // Set appropriate width for content
        lv_obj_set_width(msg_bubble, LV_SIZE_CONTENT);
        lv_obj_set_height(msg_bubble, LV_SIZE_CONTENT);

        // Don't grow
        lv_obj_set_style_flex_grow(msg_bubble, 0, 0);
    }

    // Create a full-width container for user messages to ensure right alignment
    if (strcmp(role, "user") == 0) {
        // Create a full-width container
        lv_obj_t* container = lv_obj_create(content_);
        lv_obj_set_width(container, LV_HOR_RES);
        lv_obj_set_height(container, LV_SIZE_CONTENT);

        // Make container transparent and borderless
        lv_obj_set_style_bg_opa(container, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(container, 0, 0);
        lv_obj_set_style_pad_all(container, 0, 0);

        // Move the message bubble into this container
        lv_obj_set_parent(msg_bubble, container);

        // Right align the bubble in the container
        lv_obj_align(msg_bubble, LV_ALIGN_RIGHT_MID, -25, 0);

        // Auto-scroll to this container
        lv_obj_scroll_to_view_recursive(container, LV_ANIM_ON);
    } else if (strcmp(role, "system") == 0) {
        // Create full-width container for system messages to ensure center alignment
        lv_obj_t* container = lv_obj_create(content_);
        lv_obj_set_width(container, LV_HOR_RES);
        lv_obj_set_height(container, LV_SIZE_CONTENT);

        lv_obj_set_style_bg_opa(container, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(container, 0, 0);
        lv_obj_set_style_pad_all(container, 0, 0);

        lv_obj_set_parent(msg_bubble, container);
        lv_obj_align(msg_bubble, LV_ALIGN_CENTER, 0, 0);
        lv_obj_scroll_to_view_recursive(container, LV_ANIM_ON);
    } else {
        // For assistant messages
        // Left align assistant messages
        lv_obj_align(msg_bubble, LV_ALIGN_LEFT_MID, 0, 0);

        // Auto-scroll to the message bubble
        lv_obj_scroll_to_view_recursive(msg_bubble, LV_ANIM_ON);
    }

    // Store reference to the latest message label
    chat_message_label_ = msg_text;
}

void LcdDisplay::SetPreviewImage(std::unique_ptr<LvglImage> image) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandlePreviewImage(std::move(image))) {
        return;
    }
    DisplayLockGuard lock(this);
    if (content_ == nullptr) {
        return;
    }

    if (image == nullptr) {
        return;
    }

    auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);
    // Create a message bubble for image preview
    lv_obj_t* img_bubble = lv_obj_create(content_);
    lv_obj_set_style_radius(img_bubble, 8, 0);
    lv_obj_set_scrollbar_mode(img_bubble, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_border_width(img_bubble, 0, 0);
    lv_obj_set_style_pad_all(img_bubble, lvgl_theme->spacing(4), 0);

    // Set image bubble background color (similar to system message)
    lv_obj_set_style_bg_color(img_bubble, lvgl_theme->assistant_bubble_color(), 0);
    lv_obj_set_style_bg_opa(img_bubble, LV_OPA_70, 0);

    // Set custom attribute to mark bubble type
    lv_obj_set_user_data(img_bubble, (void*)"image");

    // Create the image object inside the bubble
    lv_obj_t* preview_image = lv_image_create(img_bubble);

    // Calculate appropriate size for the image
    lv_coord_t max_width = LV_HOR_RES * 70 / 100;  // 70% of screen width
    lv_coord_t max_height = LV_VER_RES * 50 / 100; // 50% of screen height

    // Calculate zoom factor to fit within maximum dimensions
    auto img_dsc = image->image_dsc();
    lv_coord_t img_width = img_dsc->header.w;
    lv_coord_t img_height = img_dsc->header.h;
    if (img_width == 0 || img_height == 0) {
        img_width = max_width;
        img_height = max_height;
        ESP_LOGW(TAG, "Invalid image dimensions: %ld x %ld, using default dimensions: %ld x %ld", img_width, img_height, max_width, max_height);
    }

    lv_coord_t zoom_w = (max_width * 256) / img_width;
    lv_coord_t zoom_h = (max_height * 256) / img_height;
    lv_coord_t zoom = (zoom_w < zoom_h) ? zoom_w : zoom_h;

    // Ensure zoom doesn't exceed 256 (100%)
    if (zoom > 256) zoom = 256;

    // Set image properties
    lv_image_set_src(preview_image, img_dsc);
    lv_image_set_scale(preview_image, zoom);

    // Add event handler to clean up LvglImage when image is deleted
    // We need to transfer ownership of the unique_ptr to the event callback
    LvglImage* raw_image = image.release(); // Release ownership of smart pointer
    lv_obj_add_event_cb(preview_image, [](lv_event_t* e) {
        LvglImage* img = (LvglImage*)lv_event_get_user_data(e);
        if (img != nullptr) {
            delete img; // Properly release memory by deleting LvglImage object
        }
    }, LV_EVENT_DELETE, (void*)raw_image);

    // Calculate actual scaled image dimensions
    lv_coord_t scaled_width = (img_width * zoom) / 256;
    lv_coord_t scaled_height = (img_height * zoom) / 256;

    // Set bubble size to be 16 pixels larger than the image (8 pixels on each side)
    lv_obj_set_width(img_bubble, scaled_width + 16);
    lv_obj_set_height(img_bubble, scaled_height + 16);

    // Don't grow in flex layout
    lv_obj_set_style_flex_grow(img_bubble, 0, 0);

    // Center the image within the bubble
    lv_obj_center(preview_image);

    // Left align the image bubble like assistant messages
    lv_obj_align(img_bubble, LV_ALIGN_LEFT_MID, 0, 0);

    // Auto-scroll to the image bubble
    lv_obj_scroll_to_view_recursive(img_bubble, LV_ANIM_ON);
}
#else
void LcdDisplay::SetupUI() {
    DisplayLockGuard lock(this);
    LvglTheme* lvgl_theme = static_cast<LvglTheme*>(current_theme_);
    auto text_font = lvgl_theme->text_font()->font();
    auto icon_font = lvgl_theme->icon_font()->font();
    auto large_icon_font = lvgl_theme->large_icon_font()->font();

    auto screen = lv_screen_active();
    lv_obj_set_style_text_font(screen, text_font, 0);
    lv_obj_set_style_text_color(screen, lvgl_theme->text_color(), 0);
    lv_obj_set_style_bg_color(screen, lvgl_theme->background_color(), 0);

    /* Container - used as background */
    container_ = lv_obj_create(screen);
    lv_obj_set_size(container_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_radius(container_, 0, 0);
    lv_obj_set_style_pad_all(container_, 0, 0);
    lv_obj_set_style_border_width(container_, 0, 0);
    lv_obj_set_style_bg_color(container_, lvgl_theme->background_color(), 0);
    lv_obj_set_style_border_color(container_, lvgl_theme->border_color(), 0);

    /* Bottom layer: emoji_box_ - centered display */
    emoji_box_ = lv_obj_create(container_);
    lv_obj_set_size(emoji_box_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(emoji_box_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(emoji_box_, 0, 0);
    lv_obj_set_style_border_width(emoji_box_, 0, 0);
    lv_obj_align(emoji_box_, LV_ALIGN_CENTER, 0, 0);

    emoji_label_ = lv_label_create(emoji_box_);
    lv_obj_set_style_text_font(emoji_label_, large_icon_font, 0);
    lv_obj_set_style_text_color(emoji_label_, lvgl_theme->text_color(), 0);
    lv_label_set_text(emoji_label_, FONT_AWESOME_MICROCHIP_AI);

    emoji_image_ = lv_img_create(emoji_box_);
    lv_obj_center(emoji_image_);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);

    /* Middle layer: preview_image_ - centered display */
    preview_image_ = lv_image_create(container_);
    lv_obj_set_size(preview_image_, width_ / 2, height_ / 2);
    lv_obj_align(preview_image_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);

    /* Layer 1: Top bar - for status icons */
    top_bar_ = lv_obj_create(container_);
    lv_obj_set_size(top_bar_, LV_HOR_RES, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(top_bar_, 0, 0);
    lv_obj_set_style_bg_opa(top_bar_, LV_OPA_50, 0);  // 50% opacity background
    lv_obj_set_style_bg_color(top_bar_, lvgl_theme->background_color(), 0);
    lv_obj_set_style_border_width(top_bar_, 0, 0);
    lv_obj_set_style_pad_all(top_bar_, 0, 0);
    lv_obj_set_style_pad_top(top_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_bottom(top_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_left(top_bar_, lvgl_theme->spacing(4), 0);
    lv_obj_set_style_pad_right(top_bar_, lvgl_theme->spacing(4), 0);
    lv_obj_set_flex_flow(top_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_bar_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollbar_mode(top_bar_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_align(top_bar_, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t* left_icons = lv_obj_create(top_bar_);
    lv_obj_set_size(left_icons, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(left_icons, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(left_icons, 0, 0);
    lv_obj_set_style_pad_all(left_icons, 0, 0);
    lv_obj_set_style_pad_column(left_icons, lvgl_theme->spacing(2), 0);
    lv_obj_set_flex_flow(left_icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(left_icons, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    network_label_ = lv_label_create(left_icons);
    lv_label_set_text(network_label_, "");
    lv_obj_set_style_text_font(network_label_, icon_font, 0);
    lv_obj_set_style_text_color(network_label_, lvgl_theme->text_color(), 0);

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    duplex_image_ = lv_image_create(left_icons);
    lv_obj_set_size(duplex_image_, 18, 18);
    lv_obj_add_flag(duplex_image_, LV_OBJ_FLAG_HIDDEN);
#endif

    // Home 页顶部中间固定显示时间，不与连接/监听状态文字共用控件。
    clock_label_ = lv_label_create(top_bar_);
    lv_label_set_text(clock_label_, "--:--");
    lv_obj_set_style_text_font(clock_label_, text_font, 0);
    lv_obj_set_style_text_color(clock_label_, lvgl_theme->text_color(), 0);
    lv_obj_add_flag(clock_label_, LV_OBJ_FLAG_HIDDEN);

    // Right icons container
    lv_obj_t* right_icons = lv_obj_create(top_bar_);
    lv_obj_set_size(right_icons, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right_icons, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(right_icons, 0, 0);
    lv_obj_set_style_pad_all(right_icons, 0, 0);
    lv_obj_set_flex_flow(right_icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right_icons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    mute_label_ = lv_label_create(right_icons);
    lv_label_set_text(mute_label_, "");
    lv_obj_set_style_text_font(mute_label_, icon_font, 0);
    lv_obj_set_style_text_color(mute_label_, lvgl_theme->text_color(), 0);

    battery_label_ = lv_label_create(right_icons);
    lv_label_set_text(battery_label_, "");
    lv_obj_set_style_text_font(battery_label_, icon_font, 0);
    lv_obj_set_style_text_color(battery_label_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_margin_left(battery_label_, lvgl_theme->spacing(2), 0);

    /* Layer 2: Status bar - for center text labels */
    status_bar_ = lv_obj_create(container_);
    lv_obj_set_size(status_bar_, LV_HOR_RES, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(status_bar_, 0, 0);
    lv_obj_set_style_bg_opa(status_bar_, LV_OPA_TRANSP, 0);  // Transparent background
    lv_obj_set_style_border_width(status_bar_, 0, 0);
    lv_obj_set_style_pad_all(status_bar_, 0, 0);
    lv_obj_set_style_pad_top(status_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_bottom(status_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_scrollbar_mode(status_bar_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_layout(status_bar_, LV_LAYOUT_NONE, 0);  // Use absolute positioning
    lv_obj_align(status_bar_, LV_ALIGN_TOP_MID, 0, 0);  // Overlap with top_bar_

    notification_label_ = lv_label_create(status_bar_);
    lv_obj_set_width(notification_label_, LV_HOR_RES * 0.75);
    lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(notification_label_, lvgl_theme->text_color(), 0);
    lv_label_set_text(notification_label_, "");
    lv_obj_align(notification_label_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    status_label_ = lv_label_create(status_bar_);
    lv_obj_set_width(status_label_, LV_HOR_RES * 0.75);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label_, lvgl_theme->text_color(), 0);
    lv_label_set_text(status_label_, Lang::Strings::INITIALIZING);
    lv_obj_align(status_label_, LV_ALIGN_CENTER, 0, 0);

    /* Top layer: Bottom bar - fixed at bottom, minimum height 48, height can be adaptive */
    bottom_bar_ = lv_obj_create(container_);
    lv_obj_set_width(bottom_bar_, LV_HOR_RES);
    lv_obj_set_height(bottom_bar_, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(bottom_bar_, 48, 0); // Set minimum height 48
    lv_obj_set_style_radius(bottom_bar_, 0, 0);
    lv_obj_set_style_bg_color(bottom_bar_, lvgl_theme->background_color(), 0);
    lv_obj_set_style_text_color(bottom_bar_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_pad_top(bottom_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_bottom(bottom_bar_, lvgl_theme->spacing(2), 0);
    lv_obj_set_style_pad_left(bottom_bar_, lvgl_theme->spacing(4), 0);
    lv_obj_set_style_pad_right(bottom_bar_, lvgl_theme->spacing(4), 0);
    lv_obj_set_style_border_width(bottom_bar_, 0, 0);
    lv_obj_align(bottom_bar_, LV_ALIGN_BOTTOM_MID, 0, 0);

    /* chat_message_label_ placed in bottom_bar_ and vertically centered */
    chat_message_label_ = lv_label_create(bottom_bar_);
    lv_label_set_text(chat_message_label_, "");
    lv_obj_set_width(chat_message_label_, LV_HOR_RES - lvgl_theme->spacing(8)); // Subtract left and right padding
    lv_label_set_long_mode(chat_message_label_, LV_LABEL_LONG_WRAP); // Auto wrap mode
    lv_obj_set_style_text_align(chat_message_label_, LV_TEXT_ALIGN_CENTER, 0); // Center text alignment
    lv_obj_set_style_text_color(chat_message_label_, lvgl_theme->text_color(), 0);
    lv_obj_align(chat_message_label_, LV_ALIGN_CENTER, 0, 0); // Vertically and horizontally centered in bottom_bar_

    low_battery_popup_ = lv_obj_create(container_);
    lv_obj_set_scrollbar_mode(low_battery_popup_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(low_battery_popup_, LV_HOR_RES * 0.9, text_font->line_height * 2);
    lv_obj_align(low_battery_popup_, LV_ALIGN_BOTTOM_MID, 0, -lvgl_theme->spacing(4));
    lv_obj_set_style_bg_color(low_battery_popup_, lvgl_theme->low_battery_color(), 0);
    lv_obj_set_style_radius(low_battery_popup_, lvgl_theme->spacing(4), 0);

    low_battery_label_ = lv_label_create(low_battery_popup_);
    lv_label_set_text(low_battery_label_, Lang::Strings::BATTERY_NEED_CHARGE);
    lv_obj_set_style_text_color(low_battery_label_, lv_color_white(), 0);
    lv_obj_center(low_battery_label_);
    lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);

#ifdef CONFIG_LSPLATFORM
    SetupActivationUI();
    SetupImageUI();
#endif // CONFIG_LSPLATFORM
}

void LcdDisplay::SetPreviewImage(std::unique_ptr<LvglImage> image) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandlePreviewImage(std::move(image))) {
        return;
    }
    DisplayLockGuard lock(this);
    if (preview_image_ == nullptr) {
        ESP_LOGE(TAG, "Preview image is not initialized");
        return;
    }

    if (image == nullptr) {
#ifndef CONFIG_USE_XIAOLING_MESSAGE_STYLE
        esp_timer_stop(preview_timer_);
#endif // CONFIG_USE_XIAOLING_MESSAGE_STYLE
        lv_obj_remove_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
        preview_image_cached_.reset();
        return;
    }

    preview_image_cached_ = std::move(image);
    auto img_dsc = preview_image_cached_->image_dsc();
    lv_image_set_src(preview_image_, img_dsc);
    if (img_dsc->header.w > 0 && img_dsc->header.h > 0) {
        // zoom factor 0.5
        lv_image_set_scale(preview_image_, 128 * width_ / img_dsc->header.w);
    }

    // Hide emoji_box_
    lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
#ifndef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    esp_timer_stop(preview_timer_);
    ESP_ERROR_CHECK(esp_timer_start_once(preview_timer_, PREVIEW_IMAGE_DURATION_MS * 1000));
#endif // CONFIG_USE_XIAOLING_MESSAGE_STYLE
}

void LcdDisplay::SetChatMessage(const char* role, const char* content) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleChatMessage(role, content)) {
        return;
    }
    DisplayLockGuard lock(this);
    if (chat_message_label_ == nullptr) {
        return;
    }
    lv_label_set_text(chat_message_label_, content);
}
#endif

void LcdDisplay::SetHomeVisible(bool visible) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleHomeVisible(visible)) {
        return;
    }
    // 仅由持有 display lock 的导航生命周期回调调用。
    if (container_ == nullptr) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(container_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(container_, LV_OBJ_FLAG_HIDDEN);
    }
}

void LcdDisplay::SetEmotion(const char* emotion) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleEmotion(emotion, false)) {
        return;
    }
    current_emotion_ = emotion != nullptr ? emotion : "";

    // A persistent state update must not interrupt an MCP one-shot emotion.
    // The latest value is retained above and restored when the one-shot ends.
    if (one_shot_emotion_active_) {
        return;
    }

    if (animation_player_) {
        DisplayLockGuard lock(this);
        animation_player_->Stop();
    }

    if (emoji_image_ == nullptr) {
        return;
    }

    auto emoji_repository = static_cast<LvglTheme*>(current_theme_)->emoji_repository();
    const EmojiAnimation* animation = emoji_repository != nullptr ? emoji_repository->GetAnimation(emotion) : nullptr;
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    // 仅在 ROMFS 动画中找不到时，才使用旧版字体/GIF 表情名称映射。
    if (animation == nullptr) {
        auto xl_emoji = xl_emoji_mappings.find(emotion);
        if (xl_emoji != xl_emoji_mappings.end()) {
            emotion = xl_emoji->second.c_str();
            animation = emoji_repository != nullptr ? emoji_repository->GetAnimation(emotion) : nullptr;
        }
    }
#endif
    if (emoji_repository != nullptr) {
        if (animation != nullptr && (!animation->intro.empty() || !animation->loop.empty() || !animation->outro.empty())) {
            DisplayLockGuard lock(this);
            if (animation_player_ == nullptr) {
                animation_player_ = std::make_unique<PngAnimationPlayer>(emoji_image_);
            }
            animation_player_->Play(animation);
            ESP_LOGI(TAG, "Playing emoji animation: %s", emotion);
            if (emoji_label_ != nullptr) {
                lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
            return;
        }
    }
    auto image = emoji_repository != nullptr ? emoji_repository->GetEmojiImage(emotion) : nullptr;
    if (image == nullptr) {
        const char* utf8 = font_awesome_get_utf8(emotion);
        if (utf8 != nullptr && emoji_label_ != nullptr) {
            DisplayLockGuard lock(this);
            lv_label_set_text(emoji_label_, utf8);
            lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    DisplayLockGuard lock(this);
    lv_image_set_src(emoji_image_, image->image_dsc());
    lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);

#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    // In WeChat message style, if emotion is neutral, don't display it
    uint32_t child_count = lv_obj_get_child_cnt(content_);
    if (strcmp(emotion, "neutral") == 0 && child_count > 0) {
        lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    }
#endif

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    SetPreviewImage(nullptr);
#endif // CONFIG_USE_XIAOLING_MESSAGE_STYLE
}

void LcdDisplay::ShowEmotionOnce(const char* emotion) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleEmotion(emotion, true)) {
        return;
    }
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    if (emotion == nullptr || emoji_image_ == nullptr) {
        return;
    }

#ifdef CONFIG_LSPLATFORM
    // A one-shot emoji replaces an image currently shown on the Home page.
    DismissImage();
#endif

    auto* lvgl_theme = static_cast<LvglTheme*>(current_theme_);
    auto emoji_repository = lvgl_theme != nullptr ? lvgl_theme->emoji_repository() : nullptr;
    const EmojiAnimation* animation = emoji_repository != nullptr ? emoji_repository->GetAnimation(emotion) : nullptr;
    if (animation == nullptr) {
        auto xl_emoji = xl_emoji_mappings.find(emotion);
        if (xl_emoji != xl_emoji_mappings.end()) {
            emotion = xl_emoji->second.c_str();
            animation = emoji_repository != nullptr ? emoji_repository->GetAnimation(emotion) : nullptr;
        }
    }

    if (animation != nullptr &&
        (!animation->intro.empty() || !animation->loop.empty() || !animation->outro.empty())) {
        DisplayLockGuard lock(this);
        if (!lock.locked()) {
            return;
        }
        if (animation_player_ == nullptr) {
            animation_player_ = std::make_unique<PngAnimationPlayer>(emoji_image_);
        }
        one_shot_emotion_active_ = true;
        auto complete = [this]() {
            // The animation timer runs in LVGL's task. Marshal restoration and
            // persistent state back to the application task to avoid lock nesting.
            UiManager::GetInstance().Dispatch([this]() {
                // A one-shot MCP emoji must not leave the Home page on its final
                // frame. Restore the animation belonging to the current device
                // state, including TTS speaking and upload listening.
                one_shot_emotion_active_ = false;
                switch (DeviceStatus::GetState()) {
                    case kDeviceStateListening:
                        SetEmotion("聆听");
                        break;
                    case kDeviceStateSpeaking:
                        SetEmotion("说话");
                        break;
                    case kDeviceStateIdle:
                        SetEmotion("待机");
                        break;
                    default:
                        if (!current_emotion_.empty()) {
                            SetEmotion(current_emotion_.c_str());
                        }
                        break;
                }
            });
        };
        animation_player_->PlayOnce(animation, kOneShotEmotionDurationMs, std::move(complete));
        if (emoji_label_ != nullptr) {
            lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    // Static/font-backed emojis still use the normal renderer, but this call
    // Static/font-backed emojis still use the normal renderer.
    SetEmotion(emotion);
#else
    (void)emotion;
#endif
}

void LcdDisplay::SetTheme(Theme* theme) {
    DisplayLockGuard lock(this);
    if (container_ == nullptr) {
        Display::SetTheme(theme);
        return;
    }

    auto lvgl_theme = static_cast<LvglTheme*>(theme);

    // Get the active screen
    lv_obj_t* screen = lv_screen_active();

    // Set font
    auto text_font = lvgl_theme->text_font()->font();
    auto icon_font = lvgl_theme->icon_font()->font();
    auto large_icon_font = lvgl_theme->large_icon_font()->font();

    if (text_font->line_height >= 40) {
        lv_obj_set_style_text_font(mute_label_, large_icon_font, 0);
        lv_obj_set_style_text_font(battery_label_, large_icon_font, 0);
        lv_obj_set_style_text_font(network_label_, large_icon_font, 0);
    } else {
        lv_obj_set_style_text_font(mute_label_, icon_font, 0);
        lv_obj_set_style_text_font(battery_label_, icon_font, 0);
        lv_obj_set_style_text_font(network_label_, icon_font, 0);
    }

    // Set parent text color
    lv_obj_set_style_text_font(screen, text_font, 0);
    lv_obj_set_style_text_color(screen, lvgl_theme->text_color(), 0);

    // Set background image
    if (lvgl_theme->background_image() != nullptr) {
        lv_obj_set_style_bg_image_src(container_, lvgl_theme->background_image()->image_dsc(), 0);
    } else {
        lv_obj_set_style_bg_image_src(container_, nullptr, 0);
        lv_obj_set_style_bg_color(container_, lvgl_theme->background_color(), 0);
    }

    // Update top bar background color with 50% opacity
    if (top_bar_ != nullptr) {
        lv_obj_set_style_bg_opa(top_bar_, LV_OPA_50, 0);
        lv_obj_set_style_bg_color(top_bar_, lvgl_theme->background_color(), 0);
    }

    // Update status bar elements
    lv_obj_set_style_text_color(network_label_, lvgl_theme->text_color(), 0);
    if (clock_label_ != nullptr) {
        lv_obj_set_style_text_font(clock_label_, text_font, 0);
        lv_obj_set_style_text_color(clock_label_, lvgl_theme->text_color(), 0);
    }
    lv_obj_set_style_text_color(status_label_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_text_color(notification_label_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_text_color(mute_label_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_text_color(battery_label_, lvgl_theme->text_color(), 0);
    lv_obj_set_style_text_color(emoji_label_, lvgl_theme->text_color(), 0);

    // If we have the chat message style, update all message bubbles
#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    // Set content background opacity
    lv_obj_set_style_bg_opa(content_, LV_OPA_TRANSP, 0);

    // Iterate through all children of content (message containers or bubbles)
    uint32_t child_count = lv_obj_get_child_cnt(content_);
    for (uint32_t i = 0; i < child_count; i++) {
        lv_obj_t* obj = lv_obj_get_child(content_, i);
        if (obj == nullptr) continue;

        lv_obj_t* bubble = nullptr;

        // Check if this object is a container or bubble
        // If it's a container (user or system message), get its child as bubble
        // If it's a bubble (assistant message), use it directly
        if (lv_obj_get_child_cnt(obj) > 0) {
            // Might be a container, check if it's a user or system message container
            // User and system message containers are transparent
            lv_opa_t bg_opa = lv_obj_get_style_bg_opa(obj, 0);
            if (bg_opa == LV_OPA_TRANSP) {
                // This is a user or system message container
                bubble = lv_obj_get_child(obj, 0);
            } else {
                // This might be an assistant message bubble itself
                bubble = obj;
            }
        } else {
            // No child elements, might be other UI elements, skip
            continue;
        }

        if (bubble == nullptr) continue;

        // Use saved user data to identify bubble type
        void* bubble_type_ptr = lv_obj_get_user_data(bubble);
        if (bubble_type_ptr != nullptr) {
            const char* bubble_type = static_cast<const char*>(bubble_type_ptr);

            // Apply correct color based on bubble type
            if (strcmp(bubble_type, "user") == 0) {
                lv_obj_set_style_bg_color(bubble, lvgl_theme->user_bubble_color(), 0);
            } else if (strcmp(bubble_type, "assistant") == 0) {
                lv_obj_set_style_bg_color(bubble, lvgl_theme->assistant_bubble_color(), 0);
            } else if (strcmp(bubble_type, "system") == 0) {
                lv_obj_set_style_bg_color(bubble, lvgl_theme->system_bubble_color(), 0);
            } else if (strcmp(bubble_type, "image") == 0) {
                lv_obj_set_style_bg_color(bubble, lvgl_theme->system_bubble_color(), 0);
            }

            // Update border color
            lv_obj_set_style_border_color(bubble, lvgl_theme->border_color(), 0);

            // Update text color for the message
            if (lv_obj_get_child_cnt(bubble) > 0) {
                lv_obj_t* text = lv_obj_get_child(bubble, 0);
                if (text != nullptr) {
                    // Set text color based on bubble type
                    if (strcmp(bubble_type, "system") == 0) {
                        lv_obj_set_style_text_color(text, lvgl_theme->system_text_color(), 0);
                    } else {
                        lv_obj_set_style_text_color(text, lvgl_theme->text_color(), 0);
                    }
                }
            }
        } else {
            ESP_LOGW(TAG, "child[%lu] Bubble type is not found", i);
        }
    }
#else
    // Simple UI mode - just update the main chat message
    if (chat_message_label_ != nullptr) {
        lv_obj_set_style_text_color(chat_message_label_, lvgl_theme->text_color(), 0);
    }

    if (emoji_label_ != nullptr) {
        lv_obj_set_style_text_color(emoji_label_, lvgl_theme->text_color(), 0);
    }

    // Update bottom bar background color with 50% opacity
    if (bottom_bar_ != nullptr) {
        lv_obj_set_style_bg_opa(bottom_bar_, LV_OPA_50, 0);
        lv_obj_set_style_bg_color(bottom_bar_, lvgl_theme->background_color(), 0);
    }
#endif

    // Update low battery popup
    lv_obj_set_style_bg_color(low_battery_popup_, lvgl_theme->low_battery_color(), 0);

    // No errors occurred. Save theme to settings
    Display::SetTheme(lvgl_theme);
}

void LcdDisplay::SetHideSubtitle(bool hide) {
    DisplayLockGuard lock(this);
    hide_subtitle_ = hide;

    // Immediately update UI visibility based on the setting
    if (bottom_bar_ != nullptr) {
        if (hide) {
            lv_obj_add_flag(bottom_bar_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(bottom_bar_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

#ifdef CONFIG_LSPLATFORM
void LcdDisplay::SetupActivationUI() {
    DisplayLockGuard lock(this);

    auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    activation_container_ = lv_obj_create(lv_screen_active());
#else
    activation_container_ = lv_obj_create(container_);
#endif
    lv_obj_set_scrollbar_mode(activation_container_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(activation_container_, LV_HOR_RES, LV_PCT(85));
    lv_obj_set_align(activation_container_, LV_ALIGN_BOTTOM_MID);
    lv_obj_set_flex_flow(activation_container_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(activation_container_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
    lv_obj_set_style_radius(activation_container_, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(activation_container_, lvgl_theme->background_color(), LV_PART_MAIN);
    lv_obj_set_style_text_color(activation_container_, lvgl_theme->text_color(), LV_PART_MAIN);
    lv_obj_set_style_border_width(activation_container_, 0, LV_PART_MAIN);
    lv_obj_add_flag(activation_container_, LV_OBJ_FLAG_HIDDEN);

    activation_qrcode_ = lv_image_create(activation_container_);
    lv_obj_set_size(activation_qrcode_, LV_HOR_RES, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(activation_qrcode_, 1);
    lv_image_set_align(activation_qrcode_, LV_IMAGE_ALIGN_CONTAIN);

    activation_message_ = lv_label_create(activation_container_);
    lv_obj_set_size(activation_message_, LV_HOR_RES, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(activation_message_, 16, LV_PART_MAIN);
    lv_obj_set_style_text_align(activation_message_, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_long_mode(activation_message_, LV_LABEL_LONG_WRAP);
}

void LcdDisplay::ShowActivation(std::unique_ptr<LvglImage> qrcode, const std::string& message) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleActivation(std::move(qrcode), message)) {
        return;
    }
    DisplayLockGuard lock(this);
    if (activation_container_ == nullptr || activation_qrcode_ == nullptr || activation_message_ == nullptr) {
        return;
    }

    activation_qrcode_cached_ = std::move(qrcode);
    auto qrcode_dsc = activation_qrcode_cached_->image_dsc();

    lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    SetHideSubtitle(1);
    lv_obj_remove_flag(activation_container_, LV_OBJ_FLAG_HIDDEN);

    lv_image_set_src(activation_qrcode_, qrcode_dsc);
    lv_label_set_text(activation_message_, message.c_str());

    lv_task_handler();
}

void LcdDisplay::DismissActivation() {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleDismissActivation()) {
        return;
    }
    DisplayLockGuard lock(this);
    if (activation_container_ == nullptr) {
        return;
    }

    lv_obj_add_flag(activation_container_, LV_OBJ_FLAG_HIDDEN);
    lv_image_set_src(activation_qrcode_, NULL);

    lv_obj_remove_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    SetHideSubtitle(0);

    activation_qrcode_cached_.reset();
}

#ifdef CONFIG_USE_WECHAT_MESSAGE_STYLE
void LcdDisplay::SetupImageUI() {
    // WeChat message style does not need a separate image UI
}

void LcdDisplay::ShowImage(std::unique_ptr<LvglImage> image) {
    SetPreviewImage(std::move(image));
}

void LcdDisplay::DismissImage() {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleDismissImage()) {
        return;
    }
    // WeChat message style does not need a separate image UI
}
#else // !CONFIG_USE_WECHAT_MESSAGE_STYLE
void LcdDisplay::SetupImageUI() {
    DisplayLockGuard lock(this);

    auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    image_container_ = lv_obj_create(lv_screen_active());
#else
    image_container_ = lv_obj_create(container_);
#endif
    lv_obj_set_scrollbar_mode(image_container_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(image_container_, LV_HOR_RES, LV_PCT(85));
    lv_obj_set_align(image_container_, LV_ALIGN_BOTTOM_MID);
    lv_obj_set_style_bg_color(image_container_, lvgl_theme->background_color(), LV_PART_MAIN);
    lv_obj_set_style_border_width(image_container_, 0, LV_PART_MAIN);
    lv_obj_add_flag(image_container_, LV_OBJ_FLAG_HIDDEN);

    image_ = lv_image_create(image_container_);
    lv_obj_set_size(image_, LV_PCT(100), LV_PCT(100));
    lv_image_set_align(image_, LV_IMAGE_ALIGN_CONTAIN);
}

void LcdDisplay::ShowImage(std::unique_ptr<LvglImage> image) {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleImage(std::move(image))) {
        return;
    }
    DisplayLockGuard lock(this);
    if (image_container_ == nullptr || image_ == nullptr) {
        return;
    }

    image_cached_ = std::move(image);
    auto img_dsc = image_cached_->image_dsc();

    SetHideSubtitle(1);
    lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(image_container_, LV_OBJ_FLAG_HIDDEN);

    lv_image_set_src(image_, img_dsc);

    lv_task_handler();
}

void LcdDisplay::DismissImage() {
    if (ui_adapter_ != nullptr && ui_adapter_->HandleDismissImage()) {
        return;
    }
    DisplayLockGuard lock(this);
    if (image_container_ == nullptr || image_ == nullptr) {
        return;
    }

    lv_obj_add_flag(image_container_, LV_OBJ_FLAG_HIDDEN);
    lv_image_set_src(image_, NULL);

    lv_obj_remove_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    SetHideSubtitle(0);

    image_cached_.reset();
}
#endif // CONFIG_USE_WECHAT_MESSAGE_STYLE
#endif // CONFIG_LSPLATFORM
