#include "terminal_presenter.h"

#include "application.h"
#include "board.h"
#include "display/display.h"
#include "display/lvgl_display.h"
#include "miniapp.h"
#include "miniapp_store.h"
#include "system/system_info.h"
#include "ui/ui_manager.h"
#include "ui/ui_page_ids.h"
#include "ui/themes/lvgl_theme.h"
#include "wifi_manager.h"

#include <esp_app_desc.h>
#include <esp_log.h>
#include <lvgl.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define TAG "TerminalUi"

namespace {
enum class Mode { Home, Settings, Info, Manage };

Display* display_ = nullptr;
lv_obj_t* root_ = nullptr;
lv_obj_t* title_ = nullptr;
lv_obj_t* status_ = nullptr;
lv_obj_t* line_[5] = {};
lv_obj_t* hint_ = nullptr;
Mode mode_ = Mode::Home;
int selected_ = 0;
int scroll_ = 0;
std::vector<miniapp_store_entry_t> apps_;

void RefreshApps() {
#if CONFIG_MINIAPP
    apps_.clear();
    static miniapp_store_entry_t entries[16];
    const int count = miniapp_store_list(entries, 16);
    for (int i = 0; i < count; ++i) apps_.push_back(entries[i]);
#else
    apps_.clear();
#endif
}

void CreateUi() {
    auto& ui = UiManager::GetInstance();
    display_ = ui.display();
    auto* lvgl = ui.lvgl_display();
    auto* screen = lvgl ? lv_display_get_screen_active(lvgl->GetLvglDisplay()) : nullptr;
    if (display_ == nullptr || screen == nullptr) return;
    auto* theme = dynamic_cast<LvglTheme*>(display_->GetTheme());
    const lv_font_t* font = (theme && theme->text_font()) ? theme->text_font()->font() : LV_FONT_DEFAULT;
    root_ = lv_obj_create(screen);
    lv_obj_set_size(root_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_bg_color(root_, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    auto make_label = [&](int x, int y, int w, lv_color_t color) {
        lv_obj_t* label = lv_label_create(root_);
        lv_obj_set_pos(label, x, y);
        lv_obj_set_width(label, w);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, color, 0);
        lv_label_set_text(label, "");
        return label;
    };
    title_ = make_label(6, 5, 148, lv_color_hex(0x42c7a5));
    status_ = make_label(6, 21, 148, lv_color_hex(0x70cfff));
    for (int i = 0; i < 5; ++i) line_[i] = make_label(6, 38 + i * 15, 148, lv_color_hex(0xffffff));
    hint_ = make_label(6, 113, 148, lv_color_hex(0xa5b5c5));
}

void DestroyUi() {
    if (root_ != nullptr) {
        lv_obj_del(root_);
        root_ = nullptr;
    }
    title_ = status_ = hint_ = nullptr;
    for (auto& label : line_) label = nullptr;
    display_ = nullptr;
}

std::string WifiText() {
    return WifiManager::GetInstance().IsConnected() ? "Wi-Fi: 已连接" : "Wi-Fi: 未连接";
}

void Render() {
    if (root_ == nullptr || title_ == nullptr) return;
    for (auto& label : line_) lv_label_set_text(label, "");
    std::string title, status, hint;
    std::vector<std::string> items;
    int item_count = 0;
    int selected = selected_;
    if (mode_ == Mode::Home) {
        title = "小喵终端";
        status = apps_.empty() ? "暂无应用 · USB 安装" : WifiText();
        for (const auto& entry : apps_) items.emplace_back(std::string(entry.package.name) + " " + entry.package.version);
        items.emplace_back("设置");
        item_count = static_cast<int>(apps_.size()) + 1;
        selected = selected_;
        hint = "上下选择 A确认 B返回";
    } else if (mode_ == Mode::Settings) {
        title = "设置";
        status = WifiText();
        items = {"重新配网", "设备信息", "检查更新", "管理应用", "返回桌面"};
        item_count = static_cast<int>(items.size());
        hint = "上下选择 A确认 B返回";
    } else if (mode_ == Mode::Info) {
        title = "设备信息";
        status = "小喵机按键终端";
        items = {"版本 " + std::string(esp_app_get_description()->version),
                 std::string("名称 ") + SystemInfo::GetUserAgent(),
                 "无语音/无麦克风模式"};
        item_count = 0;
        hint = "按 B 返回设置";
    } else {
        title = "管理应用";
        status = "按 A 删除选中应用";
        for (const auto& entry : apps_) items.emplace_back(std::string(entry.package.name) + " (" + entry.package.id + ")");
        if (apps_.empty()) items.emplace_back("没有可删除的应用");
        item_count = static_cast<int>(apps_.size());
        hint = "上下选择 A删除 B返回";
    }
    lv_label_set_text(title_, title.c_str());
    lv_label_set_text(status_, status.c_str());
    lv_label_set_text(hint_, hint.c_str());
    const int visible = 5;
    if (item_count > 0) {
        if (selected < scroll_) scroll_ = selected;
        if (selected >= scroll_ + visible) scroll_ = selected - visible + 1;
        if (scroll_ < 0) scroll_ = 0;
        if (scroll_ > std::max(0, item_count - visible)) scroll_ = std::max(0, item_count - visible);
    } else {
        scroll_ = 0;
    }
    for (int i = 0; i < visible && scroll_ + i < static_cast<int>(items.size()); ++i) {
        int idx = scroll_ + i;
        std::string text = (idx == selected && item_count > 0 ? "> " : "  ") + items[idx];
        lv_label_set_text(line_[i], text.c_str());
    }
}

void CloseToHome() {
    mode_ = Mode::Home;
    selected_ = 0;
    scroll_ = 0;
    RefreshApps();
    Render();
}

int Open(const UiNavScreen*, void**) {
    CreateUi();
    mode_ = Mode::Home;
    selected_ = 0;
    scroll_ = 0;
    RefreshApps();
    Render();
    return 0;
}

int Show(const UiNavScreen*, void*) {
    if (root_ == nullptr) CreateUi();
    RefreshApps();
    Render();
    if (root_ != nullptr) lv_obj_clear_flag(root_, LV_OBJ_FLAG_HIDDEN);
    return 0;
}

int Pause(const UiNavScreen*, void*) {
    if (root_ != nullptr) lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    return 0;
}

int Resume(const UiNavScreen*, void*) {
    RefreshApps();
    Render();
    if (root_ != nullptr) lv_obj_clear_flag(root_, LV_OBJ_FLAG_HIDDEN);
    return 0;
}

int Close(const UiNavScreen*, void*) {
    DestroyUi();
    return 0;
}

void ActivateSelected() {
    if (mode_ == Mode::Home) {
        const int app_count = static_cast<int>(apps_.size());
        if (app_count > 0 && selected_ < app_count) {
            const std::string id = apps_[selected_].package.id;
#if CONFIG_MINIAPP
            if (miniapp_open_saved(id.c_str()) == 0) return;
#endif
            lv_label_set_text(status_, "无法启动应用");
            return;
        }
        mode_ = Mode::Settings;
        selected_ = 0;
        scroll_ = 0;
    } else if (mode_ == Mode::Settings) {
        switch (selected_) {
            case 0:
                Board::GetInstance().EnterNetworkConfigMode();
                break;
            case 1:
                mode_ = Mode::Info;
                selected_ = 0;
                scroll_ = 0;
                break;
            case 2:
                if (Application::GetInstance().RequestOtaCheck()) {
                    lv_label_set_text(status_, "正在检查更新...");
                } else {
                    lv_label_set_text(status_, "无法检查更新，请确认网络");
                }
                return;
            case 3:
                mode_ = Mode::Manage;
                selected_ = 0;
                scroll_ = 0;
                RefreshApps();
                break;
            default:
                CloseToHome();
                return;
        }
    } else if (mode_ == Mode::Manage) {
        if (selected_ >= 0 && selected_ < static_cast<int>(apps_.size())) {
            const std::string id = apps_[selected_].package.id;
            miniapp_store_remove(id.c_str());
            RefreshApps();
            if (selected_ >= static_cast<int>(apps_.size())) selected_ = std::max(0, static_cast<int>(apps_.size()) - 1);
        }
    } else {
        mode_ = Mode::Settings;
        selected_ = 1;
        scroll_ = 0;
    }
    Render();
}

void MoveSelection(int delta) {
    int count = 0;
    if (mode_ == Mode::Home) count = apps_.empty() ? 1 : static_cast<int>(apps_.size()) + 1;
    else if (mode_ == Mode::Settings) count = 5;
    else if (mode_ == Mode::Manage) count = static_cast<int>(apps_.size());
    if (count <= 0) return;
    selected_ = (selected_ + delta + count) % count;
}

void GoBack() {
    if (mode_ == Mode::Home) return;
    if (mode_ == Mode::Info) {
        mode_ = Mode::Settings;
        selected_ = 1;
    } else if (mode_ == Mode::Manage) {
        mode_ = Mode::Settings;
        selected_ = 3;
    } else {
        mode_ = Mode::Home;
        selected_ = 0;
    }
    scroll_ = 0;
    RefreshApps();
}
} // namespace

const UiNavScreen& TerminalPresenter::Screen() {
    static const UiNavScreen screen = {
        .unique_id = UI_PAGE_TERMINAL,
        .open = &Open,
        .show = &Show,
        .pause = &Pause,
        .resume = &Resume,
        .close = &Close,
    };
    return screen;
}

void TerminalPresenter::HandleKey(const char* key) {
    if (key == nullptr) return;
    const std::string pressed(key);
    UiManager::GetInstance().Dispatch([pressed]() {
        if (UiManager::GetInstance().TopScreenId() != UI_PAGE_TERMINAL) return;
        DisplayLockGuard lock(display_ != nullptr ? display_ : UiManager::GetInstance().display());
        if (!lock.locked() || root_ == nullptr) return;
        if (pressed == "up") MoveSelection(-1);
        else if (pressed == "down") MoveSelection(1);
        else if (pressed == "confirm" || pressed == "a" || pressed == "function") ActivateSelected();
        else if (pressed == "back" || pressed == "b") GoBack();
        Render();
    });
}

void TerminalPresenter::RequestRefresh() {
    UiManager::GetInstance().Dispatch([]() {
        if (root_ == nullptr) return;
        DisplayLockGuard lock(display_ != nullptr ? display_ : UiManager::GetInstance().display());
        if (!lock.locked()) return;
        RefreshApps();
        Render();
    });
}
