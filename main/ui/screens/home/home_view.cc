#include "home_view.h"

#include "display/display.h"
#include "resource/resource.h"
#include "ui/ui_manager.h"
#include "display/lvgl_display.h"
#include "ui/themes/lvgl_theme.h"
#include "xiaoling/session/session_core.h"

#include <font_awesome.h>
#include <lvgl.h>

#include <cstring>
#include <algorithm>
#include <map>
#include <utility>
#include <vector>

namespace {

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
const std::map<std::string, std::string> kEmotionAliases = {
    {"neutral", "neutral"}, {"wakeup", "聆听"}, {"speaking", "说话"},
    {"happy", "开心"}, {"laughing", "大笑"}, {"funny", "等待"},
    {"sad", "伤心"}, {"angry", "生气"}, {"crying", "伤心"},
    {"loving", "撒娇"}, {"embarrassed", "开心"}, {"surprised", "开心"},
    {"shocked", "生气"}, {"thinking", "等待"}, {"winking", "开心"},
    {"cool", "开心"}, {"relaxed", "待机"}, {"delicious", "开心"},
    {"kissy", "撒娇"}, {"confident", "开心"}, {"sleepy", "sleepy"},
    {"silly", "等待"}, {"confused", "等待"},
};
#endif

void SetTransparent(lv_obj_t* object) {
    lv_obj_set_style_bg_opa(object, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(object, 0, 0);
    lv_obj_set_style_pad_all(object, 0, 0);
}

bool IsCompactPortrait(const Display* display) {
    return display != nullptr && display->width() <= 160 && display->height() >= 200;
}

bool IsCompactLandscape(const Display* display) {
    return display != nullptr && display->width() <= 160 && display->height() <= 136;
}

size_t NextUtf8Offset(const std::string& text, size_t offset) {
    if (offset >= text.size()) {
        return text.size();
    }
    ++offset;
    while (offset < text.size() &&
           (static_cast<uint8_t>(text[offset]) & 0xc0) == 0x80) {
        ++offset;
    }
    return offset;
}

std::string LatestWrappedLines(lv_obj_t* label, const std::string& text,
                               uint8_t max_lines) {
    if (label == nullptr || text.empty() || max_lines == 0) {
        return {};
    }
    const auto* font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    const int32_t max_width = lv_obj_get_content_width(label);
    if (font == nullptr || max_width <= 0) {
        return text;
    }
    const int32_t letter_space =
        lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
    const int32_t line_space =
        lv_obj_get_style_text_line_space(label, LV_PART_MAIN);
    const int32_t max_height = lv_font_get_line_height(font) * max_lines +
                               line_space * (max_lines - 1);
    auto fits = [&](const char* value) {
        lv_point_t size{};
        lv_text_get_size(&size, value, font, letter_space, line_space,
                         max_width, LV_TEXT_FLAG_NONE);
        return size.y <= max_height;
    };
    if (fits(text.c_str())) {
        return text;
    }

    // 查找能放入指定行数的最长 UTF-8 后缀。移除开头字符后行数单调不增，
    // 因此使用二分查找，避免每次字幕更新都做完整扫描。
    std::vector<size_t> offsets{0};
    size_t offset = 0;
    while (offset < text.size()) {
        offset = NextUtf8Offset(text, offset);
        offsets.push_back(offset);
    }
    size_t low = 1;
    size_t high = offsets.size() - 1;
    while (low < high) {
        const size_t mid = low + (high - low) / 2;
        if (fits(text.c_str() + offsets[mid])) {
            high = mid;
        } else {
            low = mid + 1;
        }
    }
    size_t visible_offset = offsets[low];
    while (visible_offset < text.size() &&
           (text[visible_offset] == '\n' || text[visible_offset] == '\r' ||
            text[visible_offset] == ' ' || text[visible_offset] == '\t')) {
        ++visible_offset;
    }
    return text.substr(visible_offset);
}

}  // namespace

HomeView::HomeView(Display* display) : display_(display) {
    lvgl_ = dynamic_cast<LvglDisplay*>(display_);
    if (lvgl_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            CreateUi();
        }
    }
}

HomeView::~HomeView() {
    if (lvgl_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            DestroyUi();
        }
    }
}

void HomeView::CreateUi() {
    auto* theme = dynamic_cast<LvglTheme*>(display_->GetTheme());
    auto* screen = lv_display_get_screen_active(lvgl_->GetLvglDisplay());
    if (theme == nullptr || screen == nullptr) {
        return;
    }

    auto* text_font = theme->text_font() != nullptr ? theme->text_font()->font() : nullptr;
    auto* icon_font = theme->icon_font() != nullptr ? theme->icon_font()->font() : nullptr;
    auto* large_font = theme->large_icon_font() != nullptr ? theme->large_icon_font()->font() : nullptr;
    const auto layout = display_->GetLayout();
    const bool inset_header = layout.status_bar_width > 0;
    const bool inset_content = layout.chat_bar_width > 0;
    const int32_t header_width = inset_header ? layout.status_bar_width : LV_HOR_RES;
    const int32_t content_width = layout.chat_bar_width;
    const int32_t bottom_offset = layout.chat_bar_bottom_offset >= 0
        ? layout.chat_bar_bottom_offset : theme->spacing(4);

    root_ = lv_obj_create(screen);
    lv_obj_set_size(root_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_bg_color(root_, theme->background_color(), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(root_, LV_OBJ_FLAG_SCROLLABLE);

#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    lv_obj_set_flex_flow(root_, LV_FLEX_FLOW_COLUMN);
    if (inset_header || inset_content) {
        lv_obj_set_style_pad_top(root_, layout.status_bar_top_offset, 0);
        lv_obj_set_style_pad_bottom(root_, bottom_offset, 0);
        lv_obj_set_flex_align(root_, LV_FLEX_ALIGN_START,
                             LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }

    auto* top_bar = lv_obj_create(root_);
    lv_obj_set_size(top_bar, header_width, LV_SIZE_CONTENT);
    SetTransparent(top_bar);
    lv_obj_set_style_pad_hor(top_bar, inset_header ? 0 : theme->spacing(4), 0);
    lv_obj_set_style_pad_ver(top_bar, theme->spacing(2), 0);
    lv_obj_set_flex_flow(top_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    network_label_ = lv_label_create(top_bar);
    lv_label_set_text(network_label_, "");
    if (icon_font != nullptr) {
        lv_obj_set_style_text_font(network_label_, icon_font, 0);
    }
    lv_obj_set_style_text_color(network_label_, theme->text_color(), 0);

    status_label_ = lv_label_create(root_);
    lv_obj_set_width(status_label_, inset_header ? header_width : LV_HOR_RES * 80 / 100);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label_, theme->text_color(), 0);
    if (inset_header && text_font != nullptr) {
        lv_obj_set_style_text_font(status_label_, text_font, 0);
    }
    lv_label_set_text(status_label_, "");
    lv_obj_set_style_min_height(status_label_, text_font != nullptr ? text_font->line_height : 0, 0);

    notification_label_ = lv_label_create(root_);
    lv_obj_set_width(notification_label_, inset_header ? header_width : LV_HOR_RES * 80 / 100);
    lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(notification_label_, theme->text_color(), 0);
    lv_label_set_text(notification_label_, "");
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    content_ = lv_obj_create(root_);
    lv_obj_set_width(content_, inset_content ? content_width : LV_HOR_RES);
    lv_obj_set_flex_grow(content_, 1);
    lv_obj_set_style_pad_all(content_, theme->spacing(4), 0);
    lv_obj_set_style_bg_color(content_, theme->chat_background_color(), 0);
    lv_obj_set_style_border_width(content_, 0, 0);
    lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content_, theme->spacing(4), 0);
    lv_obj_set_scroll_dir(content_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);

    subtitle_label_ = lv_label_create(root_);
    lv_obj_set_width(subtitle_label_, inset_content ? content_width : LV_HOR_RES * 90 / 100);
    // Keep long streamed TTS text inside the lower subtitle area. Three
    // lines fit the 240px panel without covering the bottom of the face.
    lv_label_set_long_mode(subtitle_label_, LV_LABEL_LONG_WRAP);
    if (text_font != nullptr) {
        lv_obj_set_style_text_font(subtitle_label_, text_font, 0);
    }
    // 单行字幕贴住区域底部；换行时标签按内容高度向上增长，最多三行。
    lv_obj_set_height(subtitle_label_, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(
        subtitle_label_,
        text_font != nullptr
            ? text_font->line_height * (IsCompactLandscape(display_) ? 2 : 3)
            : 60,
        0);
    lv_obj_set_style_text_align(subtitle_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(subtitle_label_, theme->text_color(), 0);
    lv_obj_align(subtitle_label_, LV_ALIGN_BOTTOM_MID, 0, -theme->spacing(4));
    lv_label_set_text(subtitle_label_, "");

    emoji_image_ = lv_image_create(root_);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_FLOATING);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(emoji_image_, LV_ALIGN_CENTER, 0, -12);
    emoji_label_ = lv_label_create(root_);
    lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_style_text_color(emoji_label_, theme->text_color(), 0);
    if (large_font != nullptr) {
        lv_obj_set_style_text_font(emoji_label_, large_font, 0);
    }
    lv_label_set_text(emoji_label_, FONT_AWESOME_MICROCHIP_AI);
    lv_obj_align(emoji_label_, LV_ALIGN_CENTER, 0, -12);
#else
    emoji_box_ = lv_obj_create(root_);
    lv_obj_set_size(emoji_box_,
                    layout.emoji_scale > 1 ? LV_HOR_RES : LV_SIZE_CONTENT,
                    layout.emoji_scale > 1 ? LV_VER_RES : LV_SIZE_CONTENT);
    SetTransparent(emoji_box_);
    lv_obj_align(emoji_box_, LV_ALIGN_CENTER, 0, -12);

    emoji_label_ = lv_label_create(emoji_box_);
    lv_obj_set_style_text_color(emoji_label_, theme->text_color(), 0);
    if (large_font != nullptr) {
        lv_obj_set_style_text_font(emoji_label_, large_font, 0);
    }
    lv_label_set_text(emoji_label_, FONT_AWESOME_MICROCHIP_AI);
    emoji_image_ = lv_image_create(emoji_box_);
    lv_obj_center(emoji_image_);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);

    const bool stacked_header = IsCompactPortrait(display_);
    const bool grouped_header = stacked_header || inset_header;
    auto* header = root_;
    if (grouped_header) {
        header = lv_obj_create(root_);
        SetTransparent(header);
        lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(header, header_width, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(header, inset_header ? 0 : theme->spacing(4), 0);
        lv_obj_set_style_pad_row(header, theme->spacing(1), 0);
        if (stacked_header) lv_obj_set_flex_flow(header, LV_FLEX_FLOW_COLUMN);
        lv_obj_align(header, LV_ALIGN_TOP_MID, 0, layout.status_bar_top_offset);
    }

    auto* top_bar = lv_obj_create(header);
    lv_obj_set_size(top_bar, grouped_header ? lv_pct(100) : LV_HOR_RES, LV_SIZE_CONTENT);
    SetTransparent(top_bar);
    lv_obj_clear_flag(top_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_hor(top_bar, stacked_header ? 0 : theme->spacing(4), 0);
    lv_obj_set_style_pad_ver(top_bar, theme->spacing(2), 0);
    lv_obj_set_flex_flow(top_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (!stacked_header) lv_obj_align(top_bar, LV_ALIGN_TOP_MID, 0, 0);

    auto* left_icons = lv_obj_create(top_bar);
    lv_obj_set_size(left_icons, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    SetTransparent(left_icons);
    lv_obj_set_style_pad_column(left_icons, theme->spacing(2), 0);
    lv_obj_set_flex_flow(left_icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(left_icons, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    network_label_ = lv_label_create(left_icons);
    lv_label_set_text(network_label_, "");
    if (icon_font != nullptr) {
        lv_obj_set_style_text_font(network_label_, icon_font, 0);
    }
    lv_obj_set_style_text_color(network_label_, theme->text_color(), 0);
    duplex_image_ = lv_image_create(left_icons);
    lv_obj_set_size(duplex_image_, 18, 18);
    lv_obj_add_flag(duplex_image_, LV_OBJ_FLAG_HIDDEN);
    tf_card_label_ = lv_label_create(left_icons);
    lv_label_set_text(tf_card_label_, FONT_AWESOME_SD_CARD);
    if (icon_font != nullptr) {
        lv_obj_set_style_text_font(tf_card_label_, icon_font, 0);
    }
    lv_obj_set_style_text_color(tf_card_label_, theme->text_color(), 0);
    lv_obj_add_flag(tf_card_label_, LV_OBJ_FLAG_HIDDEN);

    clock_label_ = lv_label_create(top_bar);
    lv_label_set_text(clock_label_, "--:--");
    if (text_font != nullptr) {
        lv_obj_set_style_text_font(clock_label_, text_font, 0);
    }
    lv_obj_set_style_text_color(clock_label_, theme->text_color(), 0);
    lv_obj_add_flag(clock_label_, LV_OBJ_FLAG_HIDDEN);

#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    auto* right_icons = lv_obj_create(top_bar);
    // Both status images start hidden. A content-sized parent can therefore be
    // laid out as 0x0 and keep clipping the alarm when it becomes visible later
    // (especially on USB-powered devices where the battery icon stays hidden).
    // Reserve the complete alarm + gap + battery area from the beginning.
    lv_obj_set_size(right_icons, 20 + theme->spacing(2) + 24, 20);
    SetTransparent(right_icons);
    lv_obj_set_style_pad_column(right_icons, theme->spacing(2), 0);
    lv_obj_set_flex_flow(right_icons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right_icons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    alarm_image_ = lv_image_create(right_icons);
    lv_obj_set_size(alarm_image_, 20, 20);
    ResourceData alarm_asset;
    if (Resource::Get(ResourcePackage::Respak,
                           "/icon/alarm/ic_status_alarm.png", alarm_asset)) {
        alarm_icon_ = std::make_unique<LvglRawImage>(
            const_cast<uint8_t*>(alarm_asset.address), alarm_asset.size);
        lv_image_set_src(alarm_image_, alarm_icon_->image_dsc());
    }
    lv_obj_add_flag(alarm_image_, LV_OBJ_FLAG_HIDDEN);

    battery_image_ = lv_image_create(right_icons);
    lv_obj_set_size(battery_image_, 24, 20);
    lv_obj_add_flag(battery_image_, LV_OBJ_FLAG_HIDDEN);
#endif

    auto* status_parent = grouped_header ? header : root_;
    const int32_t inline_status_width = inset_header
        ? header_width - 2 * (20 + theme->spacing(2) + 24)
        : LV_HOR_RES * 75 / 100;
    if (stacked_header) {
        // The fixed status slot prevents status/notification swaps from moving
        // the icon row or changing the space reserved at the top of the page.
        status_parent = lv_obj_create(header);
        SetTransparent(status_parent);
        lv_obj_clear_flag(status_parent, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(status_parent, lv_pct(100),
                        text_font != nullptr ? text_font->line_height : 20);
    }

    status_label_ = lv_label_create(status_parent);
    lv_obj_set_width(status_label_, stacked_header ? lv_pct(100) : inline_status_width);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label_, theme->text_color(), 0);
    if (inset_header && text_font != nullptr) {
        lv_obj_set_style_text_font(status_label_, text_font, 0);
    }
    lv_label_set_text(status_label_, "");
    lv_obj_align(status_label_, grouped_header ? LV_ALIGN_CENTER : LV_ALIGN_TOP_MID,
                 0, grouped_header ? 0 : theme->spacing(6));

    notification_label_ = lv_label_create(status_parent);
    lv_obj_set_width(notification_label_, stacked_header ? lv_pct(100) : inline_status_width);
    if (grouped_header) {
        lv_label_set_long_mode(notification_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    }
    lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(notification_label_, theme->text_color(), 0);
    lv_label_set_text(notification_label_, "");
    lv_obj_align(notification_label_, grouped_header ? LV_ALIGN_CENTER : LV_ALIGN_TOP_MID,
                 0, grouped_header ? 0 : theme->spacing(6));
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    chat_message_label_ = lv_label_create(root_);
    lv_label_set_text(chat_message_label_, "");
    lv_obj_set_width(chat_message_label_, inset_content ? content_width : LV_HOR_RES - theme->spacing(8));
    lv_label_set_long_mode(chat_message_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(chat_message_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(chat_message_label_, theme->text_color(), 0);
    lv_obj_align(chat_message_label_, LV_ALIGN_BOTTOM_MID, 0, -bottom_offset);

    subtitle_label_ = lv_label_create(root_);
    lv_obj_set_width(subtitle_label_, inset_content ? content_width : LV_HOR_RES * 90 / 100);
    // Presenter 负责推进句段；当前句段在内容高度自适应的标签内换行，
    // 不用省略号替换尾部。标签底部对齐，新增行向上扩展，最多三行。
    lv_obj_set_height(subtitle_label_, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(
        subtitle_label_,
        text_font != nullptr
            ? text_font->line_height * (IsCompactLandscape(display_) ? 2 : 3)
            : 60,
        0);
    lv_label_set_long_mode(subtitle_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(subtitle_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(subtitle_label_, theme->text_color(), 0);
    if (text_font != nullptr) {
        lv_obj_set_style_text_font(subtitle_label_, text_font, 0);
    }
    lv_obj_align(subtitle_label_, LV_ALIGN_BOTTOM_MID, 0, -bottom_offset);
    lv_label_set_text(subtitle_label_, "");
    lv_obj_add_flag(subtitle_label_, LV_OBJ_FLAG_HIDDEN);
#endif

    music_bar_ = lv_obj_create(root_);
    lv_obj_set_size(music_bar_, inset_content ? content_width : LV_HOR_RES * 90 / 100, LV_SIZE_CONTENT);
    SetTransparent(music_bar_);
    lv_obj_set_style_pad_column(music_bar_, theme->spacing(2), 0);
    lv_obj_set_flex_flow(music_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(music_bar_, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(music_bar_, LV_OBJ_FLAG_FLOATING);
    lv_obj_add_flag(music_bar_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(music_bar_, LV_ALIGN_BOTTOM_MID, 0,
                 -bottom_offset + ((inset_header || inset_content)
                     ? lv_obj_get_style_pad_bottom(root_, LV_PART_MAIN) : 0));

    music_icon_label_ = lv_label_create(music_bar_);
    lv_label_set_text(music_icon_label_, FONT_AWESOME_MUSIC);
    if (icon_font != nullptr) {
        lv_obj_set_style_text_font(music_icon_label_, icon_font, 0);
    }
    lv_obj_set_style_text_color(music_icon_label_, theme->text_color(), 0);

    music_title_label_ = lv_label_create(music_bar_);
    lv_obj_set_width(music_title_label_, inset_content ? 0 : LV_HOR_RES * 72 / 100);
    if (inset_content) {
        lv_obj_set_flex_grow(music_title_label_, 1);
    }
    // 始终只显示当前曲目；歌名超出可用宽度时循环滚动，确保完整可见。
    lv_label_set_long_mode(music_title_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(music_title_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(music_title_label_, theme->text_color(), 0);
    if (text_font != nullptr) {
        lv_obj_set_style_text_font(music_title_label_, text_font, 0);
    }
    lv_label_set_text(music_title_label_, "");

#ifdef CONFIG_LSPLATFORM
    image_container_ = lv_obj_create(root_);
    lv_obj_set_size(image_container_, static_cast<int>(160 * layout.image_scale),
                    static_cast<int>(120 * layout.image_scale));
    lv_obj_align(image_container_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(image_container_, theme->background_color(), 0);
    lv_obj_set_style_border_width(image_container_, 0, 0);
    lv_obj_set_style_pad_all(image_container_, 0, 0);
    lv_obj_add_flag(image_container_, LV_OBJ_FLAG_HIDDEN);
    image_ = lv_image_create(image_container_);
    lv_obj_set_size(image_, LV_PCT(100), LV_PCT(100));
    lv_image_set_align(image_, LV_IMAGE_ALIGN_CONTAIN);
#endif

    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

void HomeView::DestroyUi() {
    if (notification_timer_ != nullptr) {
        lv_timer_delete(notification_timer_);
        notification_timer_ = nullptr;
    }
    if (animation_player_ != nullptr) {
        animation_player_->Stop();
        animation_player_.reset();
    }
    image_cached_.reset();
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    content_ = nullptr;
    subtitle_label_ = nullptr;
    emoji_box_ = nullptr;
    emoji_label_ = nullptr;
    emoji_image_ = nullptr;
    network_label_ = nullptr;
    tf_card_label_ = nullptr;
    duplex_image_ = nullptr;
    clock_label_ = nullptr;
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    alarm_image_ = nullptr;
    alarm_icon_.reset();
    battery_image_ = nullptr;
    battery_icon_.reset();
    battery_icon_index_ = -1;
#endif
    status_label_ = nullptr;
    notification_label_ = nullptr;
    chat_message_label_ = nullptr;
    music_bar_ = nullptr;
    music_icon_label_ = nullptr;
    music_title_label_ = nullptr;
#ifdef CONFIG_LSPLATFORM
    image_container_ = nullptr;
    image_ = nullptr;
#endif
}

void HomeView::Show() {
    if (lvgl_ != nullptr && root_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
            for (auto* label : {status_label_, music_title_label_}) {
                if (label != nullptr) lv_label_set_long_mode(label, LV_LABEL_LONG_SCROLL_CIRCULAR);
            }
        }
    } else if (display_ != nullptr) {
        display_->SetHomeVisible(true);
    }
}

void HomeView::Hide() {
    if (lvgl_ != nullptr && root_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
            if (animation_player_ != nullptr) {
                animation_player_->Stop();
            }
            one_shot_emotion_active_ = false;
            for (auto* label : {status_label_, music_title_label_}) {
                if (label != nullptr) lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
            }
            if (notification_label_ != nullptr) lv_label_set_text(notification_label_, "");
            if (notification_timer_ != nullptr) {
                NotificationTimerCallback(notification_timer_);
            }
        }
    } else if (display_ != nullptr) {
        display_->SetHomeVisible(false);
#ifdef CONFIG_LSPLATFORM
        display_->DismissImage();
#endif
    }
}

std::string HomeView::ResolveEmotion(const std::string& emotion) const {
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    const auto it = kEmotionAliases.find(emotion);
    return it == kEmotionAliases.end() ? emotion : it->second;
#else
    return emotion;
#endif
}

void HomeView::RenderEmotion(const std::string& emotion, bool one_shot, uint32_t duration_ms) {
    if (lvgl_ == nullptr || emoji_image_ == nullptr || emotion.empty()) {
        return;
    }
    auto* theme = dynamic_cast<LvglTheme*>(display_->GetTheme());
    auto emoji_store = theme != nullptr ? theme->emoji_repository() : nullptr;
    const auto resolved = ResolveEmotion(emotion);
    const EmojiAnimation* animation = emoji_store != nullptr ? emoji_store->GetAnimation(resolved) : nullptr;
    const auto* image = emoji_store != nullptr ? emoji_store->GetEmojiImage(resolved.c_str()) : nullptr;

    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }
    // 隐藏后已投递的单次动画回调也不能重新启动播放器。
    if (root_ != nullptr && lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    if (image_visible_) {
        if (emoji_box_ != nullptr) {
            lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
        }
        if (emoji_image_ != nullptr) {
            lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
        }
        if (emoji_label_ != nullptr) {
            lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    const auto emoji_scale = display_->GetLayout().emoji_scale;
    lv_image_set_scale(emoji_image_, static_cast<uint32_t>(256 * emoji_scale));
    // Avoid bilinear sampling on every enlarged animation frame.
    lv_image_set_antialias(emoji_image_, emoji_scale <= 1.0f);
    // Small portrait panels need the same animation assets fitted between
    // the status bar and subtitles. Leave larger existing layouts unchanged.
    if (IsCompactPortrait(display_)) {
        const LvglImage* first_frame = image;
        if (animation != nullptr) {
            for (const auto* phase : {&animation->intro, &animation->loop, &animation->outro}) {
                if (!phase->frames.empty()) {
                    first_frame = phase->frames.front().get();
                    break;
                }
            }
        }
        lv_image_header_t header{};
        if (first_frame != nullptr &&
            lv_image_decoder_get_info(first_frame->image_dsc(), &header) == LV_RESULT_OK &&
            header.w > 0 && header.h > 0) {
            const int scale = std::min({256,
                (display_->width() - 8) * 256 / static_cast<int>(header.w),
                (display_->height() - 112) * 256 / static_cast<int>(header.h)});
            lv_image_set_scale(emoji_image_, std::max(1, scale));
        }
    }
    if (animation != nullptr && (!animation->intro.empty() || !animation->loop.empty() || !animation->outro.empty())) {
        if (animation_player_ == nullptr) {
            animation_player_ = std::make_unique<PngAnimationPlayer>(emoji_image_);
        }
        if (one_shot) {
            one_shot_emotion_active_ = true;
            animation_player_->PlayOnce(animation, duration_ms, [this]() {
                UiManager::GetInstance().Dispatch([this]() {
                    one_shot_emotion_active_ = false;
                    if (!current_emotion_.empty()) {
                        RenderEmotion(current_emotion_, false);
                    }
                });
            });
        } else {
            animation_player_->Play(animation);
        }
        if (emoji_label_ != nullptr) {
            lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    // Static icons replace the animated image immediately.
    if (animation_player_ != nullptr) {
        animation_player_->Stop();
    }
    if (image != nullptr) {
        lv_image_set_src(emoji_image_, image->image_dsc());
        if (emoji_label_ != nullptr) {
            lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    } else if (emoji_label_ != nullptr) {
        const char* utf8 = font_awesome_get_utf8(resolved.c_str());
        if (utf8 != nullptr) {
            lv_label_set_text(emoji_label_, utf8);
            lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    if (resolved == "neutral" && content_ != nullptr && lv_obj_get_child_cnt(content_) > 0) {
        lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
        if (emoji_label_ != nullptr) {
            lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
#endif
}

void HomeView::SetEmotion(const std::string& emotion) {
    if (emotion.empty()) {
        return;
    }
    current_emotion_ = emotion;
    if (!one_shot_emotion_active_) {
        if (lvgl_ != nullptr) {
            RenderEmotion(emotion, false);
        } else if (display_ != nullptr) {
            display_->SetEmotion(emotion.c_str());
        }
    }
}

void HomeView::ShowEmotionOnce(const std::string& emotion) {
    if (lvgl_ != nullptr) {
        RenderEmotion(emotion, true, 3000);
    } else if (display_ != nullptr) {
        display_->ShowEmotionOnce(emotion.c_str());
    }
}

void HomeView::SetPowerSaveMode(bool enabled) {
    SetEmotion(enabled ? "sleepy" : "neutral");
}

void HomeView::SetText(const std::string& text) {
    SetChatMessage("system", text);
}

std::vector<SubtitlePagination::Page> HomeView::PaginateSubtitle(
        const std::string& text, uint8_t max_lines) {
    if (text.empty() || max_lines == 0) return {};
    if (lvgl_ == nullptr) {
        return SubtitlePagination::Split(text, [](std::string_view) { return true; });
    }
    DisplayLockGuard lock(display_);
    if (!lock.locked() || subtitle_label_ == nullptr) return {};
    // 标签刚创建或布局改变时，必须先拿到实际内容宽度。
    lv_obj_update_layout(subtitle_label_);
    const auto* font = lv_obj_get_style_text_font(subtitle_label_, LV_PART_MAIN);
    const int32_t width = lv_obj_get_content_width(subtitle_label_);
    if (font == nullptr || width <= 0) return {};
    const int32_t letter_space =
        lv_obj_get_style_text_letter_space(subtitle_label_, LV_PART_MAIN);
    const int32_t line_space =
        lv_obj_get_style_text_line_space(subtitle_label_, LV_PART_MAIN);
    const int32_t height = lv_font_get_line_height(font) * max_lines +
                           line_space * (max_lines - 1);
    return SubtitlePagination::Split(text, [&](std::string_view page) {
        const std::string terminated(page);
        lv_point_t size{};
        lv_text_get_size(&size, terminated.c_str(), font, letter_space, line_space,
                         width, LV_TEXT_FLAG_NONE);
        return size.y <= height;
    });
}

void HomeView::SetSubtitleText(const std::string& text, uint8_t max_lines) {
    if (lvgl_ == nullptr) {
        if (display_ != nullptr) {
            display_->SetChatMessage("system", text.c_str());
        }
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }
    if (subtitle_label_ != nullptr) {
        const std::string visible_text =
            LatestWrappedLines(subtitle_label_, text, max_lines);
        const auto* font = lv_obj_get_style_text_font(subtitle_label_, LV_PART_MAIN);
        const int32_t line_space =
            lv_obj_get_style_text_line_space(subtitle_label_, LV_PART_MAIN);
        if (font != nullptr && max_lines > 0) {
            lv_obj_set_style_max_height(
                subtitle_label_, lv_font_get_line_height(font) * max_lines +
                                     line_space * (max_lines - 1), 0);
        }
        lv_label_set_text(subtitle_label_, visible_text.c_str());
        if (text.empty()) {
            lv_obj_add_flag(subtitle_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            if (music_bar_ != nullptr) {
                lv_obj_add_flag(music_bar_, LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_remove_flag(subtitle_label_, LV_OBJ_FLAG_HIDDEN);
            // Image/animation widgets may be created or refreshed after the
            // subtitle label. Keep spoken text on the top visual layer.
            lv_obj_move_foreground(subtitle_label_);
        }
    }
#if !CONFIG_USE_WECHAT_MESSAGE_STYLE
    // Timeline data can arrive while audio is still prebuffering. Clearing the
    // old subtitle at that point must not hide the final IAT text during the
    // thinking phase. Hide it only when a real TTS subtitle is displayed.
    if (!text.empty() && chat_message_label_ != nullptr) {
        lv_obj_add_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);
    }
#endif
}

void HomeView::SetChatMessage(const std::string& role, const std::string& text) {
    if (lvgl_ == nullptr) {
        if (display_ != nullptr) {
            display_->SetChatMessage(role.c_str(), text.c_str());
        }
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }
#if CONFIG_USE_WECHAT_MESSAGE_STYLE
    if (content_ == nullptr || text.empty()) {
        return;
    }
    constexpr uint32_t kMaxMessages = 40;
    if (lv_obj_get_child_cnt(content_) >= kMaxMessages) {
        lv_obj_delete(lv_obj_get_child(content_, 0));
    }
    auto* theme = dynamic_cast<LvglTheme*>(display_->GetTheme());
    auto* bubble = lv_obj_create(content_);
    lv_obj_set_width(bubble, LV_SIZE_CONTENT);
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(bubble, 8, 0);
    lv_obj_set_style_border_width(bubble, 0, 0);
    lv_obj_set_style_pad_all(bubble, theme != nullptr ? theme->spacing(4) : 8, 0);
    auto* label = lv_label_create(bubble);
    lv_label_set_text(label, text.c_str());
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, LV_HOR_RES * 85 / 100);
    if (theme != nullptr) {
        lv_obj_set_style_bg_color(bubble,
            role == "user" ? theme->user_bubble_color() :
            role == "system" ? theme->system_bubble_color() : theme->assistant_bubble_color(), 0);
        lv_obj_set_style_text_color(label,
            role == "system" ? theme->system_text_color() : theme->text_color(), 0);
    }
    lv_obj_scroll_to_view_recursive(bubble, LV_ANIM_ON);
#else
    if (!text.empty() && music_bar_ != nullptr) {
        lv_obj_add_flag(music_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    if (chat_message_label_ != nullptr) {
        const std::string visible_text = role == "system"
            ? LatestWrappedLines(chat_message_label_, text, 3) : text;
        lv_label_set_text(chat_message_label_, visible_text.c_str());
        lv_obj_remove_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (subtitle_label_ != nullptr) {
        lv_obj_add_flag(subtitle_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (role != "system" && emoji_label_ != nullptr) {
        lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    }
#endif
}

void HomeView::ShowNotification(const std::string& text, int duration_ms) {
    if (lvgl_ == nullptr || notification_label_ == nullptr) {
        if (display_ != nullptr) {
            display_->ShowNotification(text, duration_ms);
        }
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }
    lv_label_set_text(notification_label_, text.c_str());
    lv_obj_remove_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);
    if (status_label_ != nullptr) {
        lv_obj_add_flag(status_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (notification_timer_ != nullptr) {
        lv_timer_delete(notification_timer_);
    }
    notification_timer_ = lv_timer_create(&HomeView::NotificationTimerCallback,
                                          duration_ms > 0 ? duration_ms : 1, this);
    lv_timer_set_repeat_count(notification_timer_, 1);
}

void HomeView::NotificationTimerCallback(lv_timer_t* timer) {
    auto* view = static_cast<HomeView*>(lv_timer_get_user_data(timer));
    if (view != nullptr) {
        if (view->notification_label_ != nullptr) {
            lv_obj_add_flag(view->notification_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (view->status_label_ != nullptr) {
            lv_obj_remove_flag(view->status_label_, LV_OBJ_FLAG_HIDDEN);
        }
        view->notification_timer_ = nullptr;
    }
    lv_timer_delete(timer);
}

void HomeView::SetWifiIcon(const std::string& icon) {
    if (lvgl_ != nullptr && network_label_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            lv_label_set_text(network_label_, icon.c_str());
        }
    } else if (display_ != nullptr) {
        display_->SetNetworkIcon(icon.c_str());
    }
}

void HomeView::SetAlarmActive(bool active) {
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    if (lvgl_ == nullptr || alarm_image_ == nullptr) return;

    DisplayLockGuard lock(display_);
    if (!lock.locked()) return;
    if (!active) {
        lv_obj_add_flag(alarm_image_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_update_layout(lv_obj_get_parent(alarm_image_));
        return;
    }

    if (alarm_icon_ == nullptr) {
        ResourceData asset;
        if (!Resource::Get(ResourcePackage::Respak,
                                "/icon/alarm/ic_status_alarm.png", asset)) {
            lv_obj_add_flag(alarm_image_, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        alarm_icon_ = std::make_unique<LvglRawImage>(
            const_cast<uint8_t*>(asset.address), asset.size);
        lv_image_set_src(alarm_image_, alarm_icon_->image_dsc());
    }
    lv_obj_remove_flag(alarm_image_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(lv_obj_get_parent(alarm_image_));
#else
    (void)active;
#endif
}

void HomeView::SetBattery(int level, bool charging) {
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    if (lvgl_ == nullptr || battery_image_ == nullptr) {
        return;
    }

    // The BOX3 ADC estimator reports zero capacity when the battery input is
    // below the valid battery-voltage range (including no battery connected).
    // Keep power0 for a real 1%-10% battery, but hide the indicator for this
    // zero-capacity/no-battery state.
    if (level <= 0) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            lv_obj_add_flag(battery_image_, LV_OBJ_FLAG_HIDDEN);
            battery_icon_.reset();
            battery_icon_index_ = -1;
        }
        return;
    }

    const int clamped_level = std::max(0, std::min(level, 100));
    // The asset set has ten levels: power0/charging0 represents 10% or less,
    // and power9/charging9 represents the 91-100% range.
    const int icon_index = clamped_level <= 10 ? 0 : std::min(9, (clamped_level - 1) / 10);

    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }

    if (battery_icon_ == nullptr || battery_icon_index_ != icon_index ||
        battery_icon_charging_ != charging) {
        const std::string path = std::string(charging ? "/icon/battery/ic_status_charging" :
                                              "/icon/battery/ic_status_power") +
                                 std::to_string(icon_index) + ".png";
        ResourceData asset;
        if (!Resource::Get(ResourcePackage::Respak, path, asset)) {
            lv_obj_add_flag(battery_image_, LV_OBJ_FLAG_HIDDEN);
            battery_icon_.reset();
            battery_icon_index_ = -1;
            return;
        }
        if (battery_icon_ != nullptr) {
            const auto* old_icon = battery_icon_->image_dsc();
            lv_image_set_src(battery_image_, nullptr);
            lv_image_cache_drop(old_icon);
        }
        battery_icon_ = std::make_unique<LvglRawImage>(
            const_cast<uint8_t*>(asset.address), asset.size);
        battery_icon_index_ = icon_index;
        battery_icon_charging_ = charging;
    }

    lv_image_set_src(battery_image_, battery_icon_->image_dsc());
    lv_obj_remove_flag(battery_image_, LV_OBJ_FLAG_HIDDEN);

#else
    (void)level;
    (void)charging;
#endif
}

void HomeView::SetStatus(const std::string& status) {
    if (lvgl_ != nullptr && status_label_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            lv_label_set_text(status_label_, status.c_str());
            lv_obj_remove_flag(status_label_, LV_OBJ_FLAG_HIDDEN);
            if (notification_label_ != nullptr) {
                lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);
            }
        }
    } else if (display_ != nullptr) {
        display_->SetStatus(status.c_str());
    }
}

void HomeView::SetMusicTrack(const MusicTrack& track, bool visible) {
    if (lvgl_ == nullptr || music_bar_ == nullptr || music_title_label_ == nullptr) {
        if (display_ != nullptr && visible) {
            display_->SetChatMessage("system", track.name.c_str());
        }
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }
    // 歌名与字幕共用底部区域；待机状态可能早于 TTS 播放结束到达。
    const bool subtitle_visible = subtitle_label_ != nullptr &&
        !lv_obj_has_flag(subtitle_label_, LV_OBJ_FLAG_HIDDEN);
    if (!visible || track.name.empty() || subtitle_visible) {
        lv_obj_add_flag(music_bar_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (music_icon_label_ != nullptr) {
        lv_label_set_text(music_icon_label_,
                          track.source == MusicSource::kTfCard
                              ? FONT_AWESOME_SD_CARD
                              : FONT_AWESOME_MUSIC);
    }
    lv_label_set_text(music_title_label_, track.name.c_str());
    lv_obj_remove_flag(music_bar_, LV_OBJ_FLAG_HIDDEN);
    if (chat_message_label_ != nullptr) {
        lv_obj_add_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_move_foreground(music_bar_);
}

void HomeView::SetTfCardPresent(bool present) {
    if (lvgl_ == nullptr || tf_card_label_ == nullptr) return;
    DisplayLockGuard lock(display_);
    if (!lock.locked()) return;
    if (present) {
        lv_obj_remove_flag(tf_card_label_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(tf_card_label_, LV_OBJ_FLAG_HIDDEN);
    }
}

void HomeView::SetTime(const std::string& time) {
    // Keep network and battery indicators readable on narrow status bars.
    if (lvgl_ != nullptr && IsCompactPortrait(display_)) return;
    if (lvgl_ != nullptr && clock_label_ != nullptr && !time.empty()) {
        DisplayLockGuard lock(display_);
        if (lock.locked()) {
            lv_label_set_text(clock_label_, time.c_str());
            lv_obj_remove_flag(clock_label_, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (display_ != nullptr && !time.empty()) {
        display_->SetClockText(time.c_str());
    }
}

#ifdef CONFIG_LSPLATFORM
void HomeView::ShowImage(std::unique_ptr<LvglImage> image) {
    if (image == nullptr) {
        return;
    }
    if (lvgl_ == nullptr || image_container_ == nullptr || image_ == nullptr) {
        if (display_ != nullptr) {
            display_->ShowImage(std::move(image));
        }
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock.locked()) {
        return;
    }
    image_cached_ = std::move(image);
    lv_image_set_src(image_, image_cached_->image_dsc());
    image_visible_ = true;
    lv_obj_remove_flag(image_container_, LV_OBJ_FLAG_HIDDEN);
    if (emoji_box_ != nullptr) {
        lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    }
    if (emoji_image_ != nullptr) {
        lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    }
}

void HomeView::HideImage() {
    if (lvgl_ != nullptr && image_container_ != nullptr) {
        {
            DisplayLockGuard lock(display_);
            if (lock.locked()) {
                image_visible_ = false;
                lv_obj_add_flag(image_container_, LV_OBJ_FLAG_HIDDEN);
                // ShowImage 会隐藏整个表情父容器；退出图片模式时必须先恢复
                // 父容器，仅恢复子动画仍会被 LVGL 的父级隐藏状态裁掉。
                if (emoji_box_ != nullptr) {
                    lv_obj_remove_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
                }
                if (image_ != nullptr) {
                    lv_image_set_src(image_, nullptr);
                }
                image_cached_.reset();
            }
        }
        if (!current_emotion_.empty()) {
            RenderEmotion(current_emotion_, false);
        }
    } else if (display_ != nullptr) {
        display_->DismissImage();
    }
}
#endif

void HomeView::SetDuplexMode(DuplexMode mode) {
#ifdef CONFIG_USE_XIAOLING_MESSAGE_STYLE
    if (lvgl_ != nullptr && duplex_image_ != nullptr) {
        DisplayLockGuard lock(display_);
        if (!lock.locked()) {
            return;
        }
        if (mode == DuplexMode::kSimplex) {
            lv_obj_add_flag(duplex_image_, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        const bool full_duplex = mode == DuplexMode::kFullDuplex;
        const char* path = full_duplex
            ? "/icon/duplux/ic_status_duplex_interruptible.png"
            : "/icon/duplux/ic_status_duplex_non_interruptible.png";
        auto& icon = full_duplex ? full_duplex_icon_ : half_duplex_icon_;
        if (!icon) {
            ResourceData asset;
            if (!Resource::Get(ResourcePackage::Respak, path, asset)) {
                lv_obj_add_flag(duplex_image_, LV_OBJ_FLAG_HIDDEN);
                return;
            }
            icon = std::make_unique<LvglRawImage>(
                const_cast<uint8_t*>(asset.address), asset.size);
        }
        lv_image_set_src(duplex_image_, icon->image_dsc());
        lv_obj_remove_flag(duplex_image_, LV_OBJ_FLAG_HIDDEN);
    } else if (display_ != nullptr) {
        display_->SetDuplexMode(mode);
    }
#else
    if (display_ != nullptr) {
        display_->SetDuplexMode(mode);
    }
#endif
}
