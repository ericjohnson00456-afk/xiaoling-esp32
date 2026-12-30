#include "wifi_board.h"
#include "application.h"
#include "button.h"
#include "codecs/audio_codec.h"
#include "config.h"
#include "pairing.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <lwip/sockets.h>

// Trusted LAN only. Unicast, signed 16-bit little-endian PCM, 20 ms per datagram.
// The device-specific marker prevents accidental cross-talk, not packet capture.
class MacCodec final : public AudioCodec {
    static constexpr int kFrame = 320;
    struct Packet {
        char marker[32];
        char type;
        uint8_t seq;
        int16_t pcm[kFrame];
    };
    static constexpr int kHeader = offsetof(Packet, pcm);
    static_assert(kHeader == 34);
    Packet rx_{}, tx_{};
    std::atomic<int> fd_{-1};
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
    sockaddr_in peer_{};
    int64_t expires_ = 0;
    int64_t read_clock_ = 0, write_clock_ = 0;
    uint8_t last_seq_ = 0;
    bool have_seq_ = false;

    static void Pace(int64_t &due, int count) {
        const auto now = esp_timer_get_time();
        if (due < now - 40000)
            due = now;
        due += count * 1000000LL / 16000;
        if (due > now) {
            auto ticks = (due - now) * configTICK_RATE_HZ / 1000000;
            if (ticks > 0)
                vTaskDelay(ticks);
        }
    }

    int Read(int16_t *dest, int samples) override {
        Pace(read_clock_, samples);
        memset(dest, 0, samples * sizeof(*dest));
        int fd = fd_.load();
        if (fd < 0 || samples != kFrame)
            return samples;
        const bool active = Application::GetInstance().GetDeviceState() == kDeviceStateListening;
        if (!active)
            have_seq_ = false;
        for (int i = 0; i < 5; ++i) {
            sockaddr_in from{};
            socklen_t len = sizeof(from);
            const int n = recvfrom(fd, &rx_, sizeof(rx_), MSG_DONTWAIT,
                                   reinterpret_cast<sockaddr *>(&from), &len);
            if (n < 0)
                break;
            if (n < kHeader || memcmp(rx_.marker, MAC_PAIR_HEX, 32))
                continue;
            const auto now = esp_timer_get_time();
            if (n == kHeader && rx_.type == 'H') {
                portENTER_CRITICAL(&mux_);
                peer_ = from;
                expires_ = now + 1500000;
                portEXIT_CRITICAL(&mux_);
                rx_.type = active ? 'L' : 'I';
                sendto(fd, &rx_, kHeader, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&from), len);
            } else if (active && n == sizeof(rx_) && rx_.type == 'M' && now < expires_ &&
                       from.sin_addr.s_addr == peer_.sin_addr.s_addr &&
                       from.sin_port == peer_.sin_port) {
                if (have_seq_ && static_cast<int8_t>(rx_.seq - last_seq_) <= 0)
                    continue;
                last_seq_ = rx_.seq;
                have_seq_ = true;
                memcpy(dest, rx_.pcm, sizeof(rx_.pcm));
                break;
            }
        }
        return samples;
    }

    int Write(const int16_t *data, int samples) override {
        for (int offset = 0; offset < samples; offset += kFrame) {
            int count = std::min(kFrame, samples - offset);
            portENTER_CRITICAL(&mux_);
            auto target = peer_;
            auto expires = expires_;
            portEXIT_CRITICAL(&mux_);
            if (expires > esp_timer_get_time()) {
                tx_.seq++;
                for (int i = 0; i < count; i++)
                    tx_.pcm[i] = data[offset + i] * std::clamp(output_volume_, 0, 100) / 100;
                sendto(fd_.load(), &tx_, kHeader + 2 * count, MSG_DONTWAIT,
                       reinterpret_cast<sockaddr *>(&target), sizeof(target));
            }
            Pace(write_clock_, count);
        }
        return samples;
    }

  public:
    MacCodec() {
        input_sample_rate_ = output_sample_rate_ = 16000;
        memcpy(tx_.marker, MAC_PAIR_HEX, 32);
        tx_.type = 'S';
    }
    size_t InputDmaFrameSamples() const override { return kFrame; }
    size_t OutputDmaBufferBytes() const override { return 0; }
    void Open() {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(35921);
        int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s < 0 || bind(s, reinterpret_cast<sockaddr *>(&local), sizeof(local))) {
            ESP_LOGE("MacVoice", "UDP bind failed: %d", errno);
            if (s >= 0)
                close(s);
            return;
        }
        fd_ = s;
        ESP_LOGI("MacVoice", "PCM ready on UDP 35921");
    }
};

class MacVoiceBoard final : public WifiBoard {
    Button boot_{BOOT_BUTTON_GPIO};
    MacCodec codec_;

  public:
    MacVoiceBoard() {
        boot_.OnClick([this]() {
            auto &app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting)
                EnterWifiConfigMode();
            else
                app.ToggleChatState();
        });
    }
    void StartNetwork() override {
        WifiBoard::StartNetwork();
        codec_.Open();
    }
#if CONFIG_LSPLATFORM
    // No panel or PSRAM: keep activation by numeric code without loading a QR bitmap.
    ImageFetcher *GetImageFetcher() override { return nullptr; }
#endif
    bool EnterNetworkConfigMode() override {
        // ClearNetworkConfiguration has already cleared the stored credentials.
        esp_restart();
        return true;
    }
    AudioCodec *GetAudioCodec() override { return &codec_; }
};
DECLARE_BOARD(MacVoiceBoard);
