#include "application.h"

#include "alarm/alarm_service.h"
#include "event/app_event.h"

#include <esp_log.h>

#include <utility>

namespace {

constexpr char kTag[] = "ApplicationAlarm";

}  // namespace

Application::AlarmFlowState::~AlarmFlowState() {
    if (connected_subscription_id != 0) {
        AppEvent::Unsubscribe(connected_subscription_id);
    }
}

void Application::InitializeAlarm() {
    if (alarm_flow_.initialized) {
        return;
    }
    alarm_flow_.initialized = true;

    // 复用 Application 的每秒时钟事件，不额外创建闹钟定时器。
    alarm_flow_.on_clock_tick = []() {
        AlarmService::GetInstance().Tick();
    };
    // 唤醒词应先关闭当前闹钟，再继续正常唤醒会话。
    alarm_flow_.on_wake_word = []() {
        auto& alarm = AlarmService::GetInstance();
        if (alarm.IsRinging()) {
            alarm.Stop();
        }
    };
    // 小聆鉴权和 WebSocket 协议握手完成后，再开始云端闹钟全量对账。
#if !CONFIG_BOARD_TYPE_MAC_VOICE_ESP32
    alarm_flow_.connected_subscription_id = AppEvent::Subscribe(
        AppEvent::Id::XiaolingConnected, [](const AppEvent::Event&) {
            AlarmService::GetInstance().RequestCloudSync();
        });

#endif
    // 本地闹钟不依赖云端鉴权；NVS 就绪后立即恢复，校时完成后自动开始调度。
    if (!AlarmService::GetInstance().Initialize()) {
        ESP_LOGW(kTag, "本地闹钟数据恢复失败");
    }
}

uint32_t Application::StartAlarmTone(uint16_t tone_id) {
    if (!intent_manager_.Alarm().Enter()) {
        ESP_LOGW(kTag, "闹钟 Intent 入栈失败");
        return 0;
    }
    const uint32_t session_id = audio_player_.PlayAlarmTone(tone_id);
    if (session_id == 0) {
        ESP_LOGW(kTag, "闹钟提示音播放失败: id=%u", static_cast<unsigned>(tone_id));
        intent_manager_.Alarm().Exit();
    }
    return session_id;
}

uint32_t Application::StartAlarmTtsUrl(const std::string& url) {
    if (!intent_manager_.Alarm().Enter()) {
        ESP_LOGW(kTag, "闹钟 Intent 入栈失败");
        return 0;
    }
    const uint32_t session_id = audio_player_.PlayAlarmTtsUrl(url);
    if (session_id == 0) {
        ESP_LOGW(kTag, "闹钟 TTS URL 播放失败");
        intent_manager_.Alarm().Exit();
    }
    return session_id;
}

bool Application::RequestAlarmTtsUrl(const std::string& text) {
    return RequestTextTtsUrl(
        text, [](bool success, std::string url) {
            auto& app = Application::GetInstance();
            app.Schedule([success, url = std::move(url)]() mutable {
                AlarmService::GetInstance().HandleTtsUrl(success, std::move(url));
            });
        });
}

bool Application::RequestTextTtsUrl(const std::string& text,
                                    TextTtsCallback callback) {
    std::lock_guard<std::mutex> lock(xiaoling_conn_mutex_);
    if (xiaoling_conn_ == nullptr || !callback) {
        return false;
    }
    return xiaoling_conn_->RequestAlarmTtsUrl(text, std::move(callback));
}

void Application::CancelAlarmTtsRequest() {
    CancelTextTtsRequest();
}

void Application::CancelTextTtsRequest() {
    std::lock_guard<std::mutex> lock(xiaoling_conn_mutex_);
    if (xiaoling_conn_ != nullptr) {
        xiaoling_conn_->CancelAlarmTtsRequest();
    }
}

bool Application::RequestImageRecognition(const std::string& image_base64,
                                          const std::string& prompt) {
    std::lock_guard<std::mutex> lock(xiaoling_conn_mutex_);
    if (xiaoling_conn_ == nullptr) {
        return false;
    }
    if (xiaoling_conn_->IsSessionActive()) {
        ESP_LOGW(kTag, "上传按键照片前取消残留云端会话");
        xiaoling_conn_->CancelSession();
    }
    return xiaoling_conn_->RequestImageRecognition(image_base64, prompt);
}

bool Application::FetchCloudAlarmList(std::string& response_body) {
    std::lock_guard<std::mutex> lock(xiaoling_conn_mutex_);
    return xiaoling_conn_ != nullptr && xiaoling_conn_->FetchAlarmList(response_body);
}

bool Application::ResolveCustomAlarmDate(const std::string& alarm_id,
                                         std::string& date) {
    std::lock_guard<std::mutex> lock(xiaoling_conn_mutex_);
    return xiaoling_conn_ != nullptr &&
           xiaoling_conn_->ResolveCustomAlarmDate(alarm_id, date);
}

void Application::StopAlarmTone() {
    audio_player_.StopNonMusic(PlaybackEndReason::kCancelled);
    intent_manager_.Alarm().Exit();
}
