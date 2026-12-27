#include "audio/playback_stream_policy.h"
#include "audio/audio_output.h"
#include "audio/audio_yield_policy.h"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    assert(StreamingReadBytes(1024, false, true) == 128);
    assert(StreamingReadBytes(1024, true, true) == 128);
    assert(StreamingReadBytes(1024, true, false) == 1024);
    assert(StreamingReadBytes(128, true, true) == 128);
    assert(StreamingReadBytes(0, false, false) == 0);
    AudioYieldPolicy yield_policy;
    assert(yield_policy.DelayTicks(101, 10) == 0);
    assert(yield_policy.DelayTicks(103, 10) == 0);
    assert(yield_policy.DelayTicks(111, 10) == 1); // 每 20 ms 一帧，错过 phase==0 也会让步。
    assert(yield_policy.DelayTicks(113, 10) == 0);
    assert(yield_policy.DelayTicks(121, 10) == 1);
    assert(yield_policy.DelayTicks(129, 0) == 0);
    assert(kAudioTtsInitialPrebufferBytes < kAudioTtsProducerResumeBytes);
    assert(kAudioTtsRecoveryPrebufferBytes < kAudioTtsProducerResumeBytes);
    assert(kAudioTtsProducerResumeBytes < kAudioTtsMaxBufferedPcmBytes);
#ifdef CONFIG_TTS_EXTENDED_BUFFER
    assert(kAudioTtsMaxBufferedPcmBytes == 160 * 1024);
    assert(kAudioTtsProducerResumeBytes == 128 * 1024);
#else
    assert(kAudioTtsMaxBufferedPcmBytes == 96 * 1024);
    assert(kAudioTtsProducerResumeBytes == 64 * 1024);
#endif
    const auto grace = kAudioTtsUnderrunGraceMs;
    // 取走队尾、下一帧在 DMA 仍播放时到达：不许人为添加恢复停顿。
    assert(!ShouldRebufferPlayback(grace, 0, true, true, false, true));
    assert(!ShouldRebufferPlayback(grace, grace - 1, true, true, false, true));
    assert(!ShouldRebufferPlayback(grace, grace, false, true, false, true));
    assert(ShouldRebufferPlayback(grace, grace, true, true, false, true));
    assert(!ShouldRebufferPlayback(grace, grace, true, false, false, true));
    assert(!ShouldRebufferPlayback(grace, grace, true, true, true, true));
    assert(!ShouldRebufferPlayback(grace, grace, true, true, false, false));

    // 断流淡出触发窗口与淡入/淡出长度。
    assert(PlaybackUnderrunSilenceTriggerMs(0) == 0);
    assert(PlaybackUnderrunSilenceTriggerMs(20) == 20);
    assert(PlaybackUnderrunSilenceTriggerMs(grace) == 40);
    assert(PlaybackFadeSamples(0) == 0);
    assert(PlaybackFadeSamples(8000) == 40);
    assert(PlaybackFadeSamples(16000) == 80);
    assert(PlaybackFadeSamples(24000) == 120);
    assert(PlaybackFadeSamples(48000) == 240);
    assert(PlaybackFadeSamples(96000) == 240);

    // 正负尾部样本均应线性衰减到 0，且总输出精确对齐 DMA buffer 字节边界。
    std::vector<int16_t> fade_out;
    FillUnderrunFadeOutAndPadding(10000, 16000, 1000, 960, 240, fade_out);
    assert(fade_out.size() >= 80 + 240);
    assert(fade_out.front() < 10000 && fade_out.front() > 9500);
    assert(fade_out[79] == 0);
    assert(fade_out.back() == 0);
    assert(((1000 + fade_out.size() * sizeof(int16_t)) % 960) == 0);

    FillUnderrunFadeOutAndPadding(-12000, 24000, 500, 1920, 240, fade_out);
    assert(fade_out.size() >= 120 + 240);
    assert(fade_out.front() > -12000 && fade_out.front() < -11500);
    assert(fade_out[119] == 0);
    assert(fade_out.back() == 0);
    assert(((500 + fade_out.size() * sizeof(int16_t)) % 1920) == 0);

    // 末样本为 0 时仍应填充最小静音并对齐 DMA。
    FillUnderrunFadeOutAndPadding(0, 16000, 200, 960, 240, fade_out);
    assert(fade_out.size() >= 240);
    for (int16_t s : fade_out) {
        assert(s == 0);
    }
    assert(((200 + fade_out.size() * sizeof(int16_t)) % 960) == 0);

    // 恢复首帧淡入从 0 起音，末尾保持原样。
    std::vector<int16_t> fade_in(120, 8000);
    ApplyUnderrunFadeIn(fade_in.data(), fade_in.size(), 16000);
    assert(fade_in[0] == 0);
    assert(fade_in[40] == 4000);
    assert(fade_in[79] == 7900);
    assert(fade_in[80] == 8000);
    assert(fade_in[119] == 8000);

    // 重采样输入样本对齐：48k->16k 需要 >=48 且为 3 的倍数。
    assert(ResampleAlignableSamples(0, 48000, 16000) == 0);
    assert(ResampleAlignableSamples(47, 48000, 16000) == 0);
    assert(ResampleAlignableSamples(48, 48000, 16000) == 48);
    assert(ResampleAlignableSamples(1024, 48000, 16000) == 1023);
    assert(ResampleAlignableSamples(1023, 48000, 24000) == 1022);
    assert(ResampleAlignableSamples(500, 44100, 16000) == 441);
    assert(ResampleAlignableSamples(440, 44100, 16000) == 0);
    assert(ResampleAlignableSamples(17, 16000, 16000) == 17);

    std::puts("stream playback: startup/steady reads, transient empty queue, underrun fade/silence, resample align passed");
}
