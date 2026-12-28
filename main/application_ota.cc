#include "application.h"

#include "board.h"
#include "resource/resource.h"
#include "system/settings.h"
#include "shell/cmd/kv/kv_user.h"
#include "system/time_sync.h"
#include "ui/i18n/lang_config.h"
#include "ui/ui.h"
#include "ui/screens/terminal/terminal_presenter.h"
#include "ota/terminal_ota_policy.h"
#include "ui/themes/lvgl_theme_setup.h"
#include "wifi_manager.h"

#include <esp_log.h>
#include <esp_system.h>
#include <nvs.h>

#include <cstdio>

namespace {

constexpr char kTag[] = "ApplicationOta";
constexpr char kAppUpdateSuccessKey[] = "app_ota_success";
static_assert(sizeof(kAppUpdateSuccessKey) <= NVS_KEY_NAME_MAX_SIZE,
              "APP OTA success key exceeds the NVS key length limit");
constexpr EventBits_t kOtaConfirmStart = 1U << 13;
constexpr EventBits_t kOtaConfirmSkip = 1U << 14;
// OTA 下载会持续占用 CPU，但仍需低于音频实时任务（优先级 8）。
constexpr UBaseType_t kOtaTaskPriority = 7;

std::string FormatFirmwareSize(size_t size) {
    char text[32] = {};
    if (size >= 1024U * 1024U) {
        std::snprintf(text, sizeof(text), "%.1f MB",
                      static_cast<double>(size) / (1024.0 * 1024.0));
    } else if (size >= 1024U) {
        std::snprintf(text, sizeof(text), "%u KB",
                      static_cast<unsigned>(size / 1024U));
    } else {
        std::snprintf(text, sizeof(text), "%u B", static_cast<unsigned>(size));
    }
    return text;
}

}  // namespace

bool Application::RequestOtaCheck() {
    if (!TerminalOtaPolicy::CanRequest(
            ota_flow_.task_handle != nullptr,
            GetDeviceState() == kDeviceStateUpgrading,
            GetDeviceState() == kDeviceStateCheckingUpdate,
            WifiManager::GetInstance().IsConnected())) return false;
    ota_flow_.startup_check_started = false;
    StartOtaFlow();
    return ota_flow_.task_handle != nullptr;
}

void Application::StartOtaFlow() {
    // 网络重连也会产生 NetworkConnected 事件，但 OTA 只属于本次上电的
    // 启动流程，不能因为断线重连或重新配网重复检查。
    if (ota_flow_.startup_check_started) {
        ESP_LOGI(kTag, "启动 OTA 检查已执行，跳过本次网络连接事件");
        return;
    }
    ota_flow_.startup_check_started = true;

    if (ota_flow_.task_handle != nullptr) {
        ESP_LOGW(kTag, "OTA flow is already running");
        return;
    }

    ota_flow_.resources_checked = false;
    ota_flow_.completed.store(false);
    ota_flow_.succeeded.store(false);
    ota_flow_.resource_restart_pending.store(false);
    ota_flow_.confirmation_pending.store(false);
    ota_flow_.confirmation_decision.store(0);
    SetDeviceState(kDeviceStateCheckingUpdate);
    const BaseType_t result = xTaskCreate([](void* arg) {
        auto* app = static_cast<Application*>(arg);
        app->OtaTask();
        app->ota_flow_.task_handle = nullptr;
        vTaskDelete(nullptr);
    }, "ota_flow", 4096 * 3, this, kOtaTaskPriority, &ota_flow_.task_handle);
    if (result != pdPASS) {
        ota_flow_.task_handle = nullptr;
        ESP_LOGE(kTag, "Failed to create OTA flow task");
        last_error_message_ = Lang::Strings::SERVER_NOT_CONNECTED;
        CompleteOtaFlow(false);
    }
}

void Application::CompleteOtaFlow(bool succeeded) {
    ESP_LOGI(kTag, "OTA flow completed: %s", succeeded ? "success" : "failed");
    ota_flow_.client.reset();
    ota_flow_.succeeded.store(succeeded);
    ota_flow_.completed.store(true);
    const auto state = GetDeviceState();
    if (TerminalOtaPolicy::ShouldResetTerminalState(
            Board::GetInstance().IsNonVoiceTerminal(),
            state == kDeviceStateCheckingUpdate, state == kDeviceStateUpgrading)) {
        SetDeviceState(kDeviceStateIdle);
    }
    if (Board::GetInstance().IsNonVoiceTerminal()) {
        TerminalPresenter::RequestRefresh();
    }
    xEventGroupSetBits(event_group_, MAIN_EVENT_OTA_COMPLETED);
}

bool Application::HandleOtaConfirmation(bool confirm) {
    if (!ota_flow_.confirmation_pending.load()) {
        return false;
    }

    ESP_LOGI(kTag, "%s pending APP OTA", confirm ? "Confirming" : "Skipping");
    ota_flow_.confirmation_decision.store(confirm ? 1 : -1);
    if (!Board::GetInstance().IsNonVoiceTerminal()) {
        audio_player_.Stop(PlaybackEndReason::kCancelled);
    }
    xEventGroupSetBits(event_group_, confirm ? kOtaConfirmStart : kOtaConfirmSkip);
    return true;
}

void Application::OtaTask() {
    if (!TimeSync::SyncSystemTime()) {
        ESP_LOGE(kTag, "系统校时失败，停止本次 OTA 流程");
        last_error_message_ = Lang::Strings::SERVER_NOT_CONNECTED;
        CompleteOtaFlow(false);
        return;
    }

    auto& board = Board::GetInstance();
    ota_flow_.client = std::make_unique<Ota>();
    int battery_level = 0;
    bool charging = false;
    bool discharging = false;
    if (board.GetBatteryLevel(battery_level, charging, discharging) &&
        discharging && battery_level < 10) {
        ESP_LOGW(kTag, "Skip OTA on battery at %d%%", battery_level);
        PlayOtaTone(93);
        CompleteOtaFlow(true);
        return;
    }

    if (!CheckNewVersion()) {
        ESP_LOGE(kTag, "OTA 启动检查失败");
        last_error_message_ = Lang::Strings::SERVER_NOT_CONNECTED;
        CompleteOtaFlow(false);
        return;
    }
    if (Board::GetInstance().IsNonVoiceTerminal()) {
        CompleteOtaFlow(true);
        return;
    }

    esp_err_t resource_check = ESP_FAIL;
    constexpr int kResourceCheckAttempts = 3;
    for (int attempt = 1; attempt <= kResourceCheckAttempts; ++attempt) {
        resource_check = ota_flow_.client->CheckResources();
        if (resource_check == ESP_OK || resource_check == ESP_ERR_NOT_FOUND) {
            break;
        }
        ESP_LOGW(kTag, "Resource OTA URL check failed (%s), retry %d/%d",
                 esp_err_to_name(resource_check), attempt, kResourceCheckAttempts);
        if (attempt < kResourceCheckAttempts) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    if (resource_check != ESP_OK && resource_check != ESP_ERR_NOT_FOUND) {
        // Resource metadata is optional during startup. No resource partition
        // has been modified at this point, so a transport/server failure is
        // safe to treat as "local resources are current" and startup can
        // continue after the three attempts. Resource write failures are
        // reported on the UI before restarting; precondition failures are
        // retried and then skipped.
        ESP_LOGW(kTag,
                 "Resource OTA URL check failed after %d attempts (%s); treating local resources as latest and continuing",
                 kResourceCheckAttempts, esp_err_to_name(resource_check));
    }
    if (!CheckAssetsVersion()) {
        ESP_LOGE(kTag, "Resource OTA failed");
        last_error_message_ = Lang::Strings::RESOURCE_UPDATE_FAILED;
        CompleteOtaFlow(false);
        return;
    }

    CompleteOtaFlow(true);
}

bool Application::CheckAssetsVersion() {
    if (ota_flow_.resources_checked) {
        return true;
    }
    ota_flow_.resources_checked = true;

    auto& board = Board::GetInstance();
    if (!Resource::IsAvailable(ResourcePackage::Respak)) {
        ESP_LOGW(kTag, "Resource partitions are unavailable for board %s", BOARD_NAME);
        return true;
    }

    struct PendingResource {
        Ota::Resource resource;
        const char* label;
        const char* updating_text;
        const Ota::ResourceInfo& remote;
    };
    const PendingResource pending[] = {
        {Ota::Resource::Tone, "tone", Lang::Strings::UPDATING_TONE_RESOURCE,
         ota_flow_.client->GetToneResource()},
        {Ota::Resource::Emoji, "emoji", Lang::Strings::UPDATING_EMOJI_RESOURCE,
         ota_flow_.client->GetEmojiResource()},
#if !CONFIG_WAKE_WORD_DISABLED
        {Ota::Resource::WakeWord, "wake_word", Lang::Strings::UPDATING_WAKE_WORD_RESOURCE,
         ota_flow_.client->GetWakeWordResource()},
#endif
    };

    bool downloaded = false;
    bool resource_tone_played = false;
    bool emoji_downloaded = false;
    bool wake_word_downloaded = false;
    const auto restartAfterResourceFailure = [this]() -> bool {
        ota_flow_.resource_restart_pending.store(true);
        // 资源下载期间 UI 已经切换到 OTA 升级页。直接更新升级页结果，
        // 避免只更新后台 Home 页而导致用户看不到失败提示。
        Ui::ShowUpgradeResult(Lang::Strings::RESOURCE_UPDATE_RESTARTING);
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_restart();
        return false;
    };
    for (const auto& item : pending) {
        if ((item.resource == Ota::Resource::WakeWord &&
             KvOta::IsDisabled(KvOta::UpdateType::WakeWord)) ||
            (item.resource == Ota::Resource::Tone &&
             KvOta::IsDisabled(KvOta::UpdateType::Tone)) ||
            (item.resource == Ota::Resource::Emoji &&
             KvOta::IsDisabled(KvOta::UpdateType::Emoji))) {
            ESP_LOGI(kTag, "Skipping %s OTA: disabled by user KV", item.label);
            continue;
        }
        if (!item.remote.available) {
            continue;
        }
        auto before_write = [&]() {
            SetDeviceState(kDeviceStateUpgrading);
            // 先切到升级页，再播放提示音；用户能立即看到当前资源阶段。
            Ui::ShowUpgradeProgress(item.updating_text, 0);
            if (!resource_tone_played) {
                PlayOtaTone(89);
                resource_tone_played = true;
            }
            if (item.resource == Ota::Resource::WakeWord) {
                // The wake-word model points directly into its mapped ROMFS image.
                // Stop inference before the partition is unmapped and rewritten.
                audio_service_.EnableWakeWordDetection(false);
            } else if (item.resource == Ota::Resource::Tone) {
                // Every indexed tone address points into the current mmap. Do not
                // unmap or rewrite the partition until all GMF readers have exited.
                bool tone_stopped = false;
                for (int attempt = 1; attempt <= 3; ++attempt) {
                    audio_player_.Stop(PlaybackEndReason::kCancelled);
                    const TickType_t stop_started = xTaskGetTickCount();
                    while (audio_player_.IsPlaying() &&
                           xTaskGetTickCount() - stop_started < pdMS_TO_TICKS(3000)) {
                        vTaskDelay(pdMS_TO_TICKS(20));
                    }
                    if (!audio_player_.IsPlaying()) {
                        tone_stopped = true;
                        break;
                    }
                    ESP_LOGW(kTag, "Tone playback did not stop before resource update, retry %d/3",
                             attempt);
                }
                if (!tone_stopped) {
                    // 播放器无法安全停止时只跳过 tone 更新，继续检查其他资源。
                    ESP_LOGW(kTag, "Skipping tone resource update after 3 stop retries");
                    return false;
                }
            }
            board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
            return true;
        };
        const auto result = ota_flow_.client->UpgradeResource(
            item.resource, item.remote, before_write,
            [label = item.updating_text](int progress, size_t speed) {
                Ui::ShowUpgradeProgress(label, progress, speed);
            });
        if (result == Ota::ResourceUpdateResult::Skipped) {
            continue;
        }
        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
        if (result == Ota::ResourceUpdateResult::Failed) {
            ESP_LOGE(kTag, "Failed to update %s resource; rebooting in 3 seconds", item.label);
            // 资源更新失败不播放提示音，避免 tone 分区已被擦除时访问失效映射。
            // UI 提示 3 秒后自动重启，下一次启动流程会重新尝试更新。
            return restartAfterResourceFailure();
        }
        downloaded = true;
        if (item.resource == Ota::Resource::Emoji) {
            emoji_downloaded = true;
        } else if (item.resource == Ota::Resource::WakeWord) {
            wake_word_downloaded = true;
        }
    }

    if (downloaded) {
        if (emoji_downloaded &&
            !LoadEmojiResources()) {
            ESP_LOGW(kTag, "Failed to reload emoji resources after OTA");
        }
        if (wake_word_downloaded) {
            if (!audio_service_.LoadWakeWordResources()) {
                ESP_LOGW(kTag, "Failed to reload wake-word resources after OTA");
            } else {
                Ui::SetWakeWord(audio_service_.GetWakeWordName());
            }
        }
        Ui::ShowUpgradeResult(Lang::Strings::RESOURCE_UPDATE_SUCCESSFUL);
        // 先显示结果，再播放提示音和等待重启，避免 UI 状态被音频阻塞。
        PlayOtaTone(90);
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_restart();
        return true;
    }

    Ui::SetChatMessage("system", "");
    Ui::SetEmotion("microchip_ai");
    return true;
}

bool Application::CheckNewVersion() {
    Ui::SetStatus(Ui::Status::CheckingNewVersion);
    if (ota_flow_.client == nullptr) {
        return false;
    }
    const esp_err_t check_result = ota_flow_.client->CheckVersion();
    if (check_result != ESP_OK) {
        ESP_LOGW(kTag,
                 "APP OTA metadata check failed (%s); treating current firmware %s as latest and continuing",
                 esp_err_to_name(check_result), ota_flow_.client->GetCurrentVersion().c_str());
    }

    bool app_update_succeeded = false;
    {
        Settings ota_settings("ota", true);
        app_update_succeeded = ota_settings.GetBool(kAppUpdateSuccessKey, false);
        if (app_update_succeeded) {
            ota_settings.EraseKey(kAppUpdateSuccessKey);
        }
        // Settings 在析构时提交：在后续资源 OTA 可能重启之前清除标志，避免重复播报。
    }
    ESP_LOGI(kTag, "APP OTA success pending: %s", app_update_succeeded ? "yes" : "no");
    if (app_update_succeeded) {
        ESP_LOGI(kTag, "Playing APP OTA success tone 88 before resource checks");
        PlayOtaTone(88);
    }
    if (!KvOta::IsDisabled(KvOta::UpdateType::App) &&
        ota_flow_.client->HasNewVersion()) {
        ESP_LOGI(kTag, "APP OTA available: %s, waiting for user confirmation",
                 ota_flow_.client->GetFirmwareVersion().c_str());

        const std::string description = ota_flow_.client->GetFirmwareDescription().empty()
                                            ? Lang::Strings::OTA_DEFAULT_NOTES
                                            : ota_flow_.client->GetFirmwareDescription();
        char confirmation[768] = {};
        if (ota_flow_.client->GetFirmwareSize() != 0) {
            std::snprintf(confirmation, sizeof(confirmation), Lang::Strings::OTA_CONFIRM_WITH_SIZE,
                          ota_flow_.client->GetFirmwareVersion().c_str(),
                          FormatFirmwareSize(ota_flow_.client->GetFirmwareSize()).c_str(),
                          description.c_str());
        } else {
            std::snprintf(confirmation, sizeof(confirmation), Lang::Strings::OTA_CONFIRM,
                          ota_flow_.client->GetFirmwareVersion().c_str(), description.c_str());
        }
        EventBits_t decision_bits = kOtaConfirmStart;
        if (!TerminalOtaPolicy::AutoConfirmAppUpdate(Board::GetInstance().IsNonVoiceTerminal())) {
            Ui::SetStatusText(Lang::Strings::OTA_UPGRADE);
            Ui::SetEmotion("download");
            Ui::SetChatMessage("system", confirmation);

            ota_flow_.confirmation_decision.store(0);
            ota_flow_.confirmation_pending.store(true);
            PlayOtaTone(86, 3);
            decision_bits = xEventGroupWaitBits(
                event_group_, kOtaConfirmStart | kOtaConfirmSkip,
                pdTRUE, pdFALSE, portMAX_DELAY);
            ota_flow_.confirmation_pending.store(false);
            ota_flow_.confirmation_decision.store(0);
        }

        if ((decision_bits & kOtaConfirmStart) != 0) {
            ESP_LOGI(kTag, "User confirmed APP OTA: %s",
                     ota_flow_.client->GetFirmwareVersion().c_str());
            if (UpgradeFirmware(ota_flow_.client->GetFirmwareUrl(),
                                ota_flow_.client->GetFirmwareVersion())) {
                return false;
            }
            ESP_LOGW(kTag, "APP OTA failed; continuing with the current firmware");
        } else {
            ESP_LOGI(kTag, "User skipped APP OTA");
            Ui::SetChatMessage("system", "");
        }
    }
    if (KvOta::IsDisabled(KvOta::UpdateType::App) &&
        ota_flow_.client->HasNewVersion()) {
        ESP_LOGI(kTag, "Skipping APP OTA: disabled by user KV");
    }
    ota_flow_.client->MarkCurrentVersionValid();
    return true;
}

bool Application::UpgradeFirmware(const std::string& url, const std::string& version) {
    auto& board = Board::GetInstance();
    const std::string version_info = version.empty() ? "(Manual upgrade)" : version;

    ESP_LOGI(kTag, "Starting firmware upgrade from URL: %s", url.c_str());

    const bool terminal = board.IsNonVoiceTerminal();
    const bool show_ui = TerminalOtaPolicy::ShouldShowOtaUi(terminal);
    SetDeviceState(kDeviceStateUpgrading);
    if (show_ui) {
        Ui::SetStatusText(Lang::Strings::OTA_UPGRADE);
        Ui::SetEmotion("download");
        Ui::SetChatMessage("system", Lang::Strings::UPGRADING);
        Ui::SetChatMessage("system", std::string(Lang::Strings::NEW_VERSION) + version_info);
        // 提前显示升级页，避免等待提示音结束后用户才看到进度界面。
        Ui::ShowUpgradeProgress("APP", 0);
    }
    PlayOtaTone(87);

    board.SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
    if (!board.IsNonVoiceTerminal()) {
        audio_service_.Stop();
    }
    vTaskDelay(pdMS_TO_TICKS(1000));

    const bool upgrade_success = Ota::Upgrade(url, [show_ui](int progress, size_t speed) {
        if (show_ui) Ui::ShowUpgradeProgress("APP", progress, speed);
    });
    if (!upgrade_success) {
        ESP_LOGW(kTag, "Firmware download failed; keeping current firmware");
        if (!board.IsNonVoiceTerminal()) {
            audio_service_.Start();
        }
        board.SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
        if (show_ui) {
            Ui::ShowUpgradeResult(Lang::Strings::UPGRADE_FAILED);
            Ui::SetChatMessage("system", Lang::Strings::UPGRADE_FAILED);
            PlayOtaTone(92);
            Ui::SetEmotion("microchip_ai");
        }
        SetDeviceState(kDeviceStateCheckingUpdate);
        return false;
    }

    ESP_LOGI(kTag, "Firmware upgrade successful, rebooting...");
    {
        Settings ota_settings("ota", true);
        ota_settings.SetBool(kAppUpdateSuccessKey, true);
        // 必须在 esp_restart() 前析构并提交，重启不会执行局部对象析构。
    }
    ESP_LOGI(kTag, "APP OTA success marker committed for next boot");
    if (show_ui) {
        Ui::ShowUpgradeResult(Lang::Strings::UPGRADE_SUCCESSFUL_REBOOTING);
        Ui::SetChatMessage("system", Lang::Strings::UPGRADE_SUCCESSFUL_REBOOTING);
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return true;
}

void Application::PlayOtaTone(uint16_t tone_id, uint8_t repeat_count) {
    if (Board::GetInstance().IsNonVoiceTerminal()) return;
    for (uint8_t repeat = 0; repeat < repeat_count; ++repeat) {
        if (ota_flow_.confirmation_pending.load() &&
            ota_flow_.confirmation_decision.load() != 0) {
            return;
        }
        if (audio_player_.PlayTone(tone_id) == 0) {
            ESP_LOGW(kTag, "OTA tone playback failed: id=%u", static_cast<unsigned>(tone_id));
            return;
        }

        const TickType_t start = xTaskGetTickCount();
        bool started = false;
        while (xTaskGetTickCount() - start < pdMS_TO_TICKS(15000)) {
            if (ota_flow_.confirmation_pending.load() &&
                ota_flow_.confirmation_decision.load() != 0) {
                audio_player_.Stop(PlaybackEndReason::kCancelled);
                return;
            }
            if (audio_player_.IsPlaying()) {
                started = true;
            } else if (started) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}
