#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

// 分块实时流缩短单次读取目标，让小批量压缩数据尽快交给解码器；
// 非分块文件在首帧后保留 1 KiB 吞吐。
inline size_t StreamingReadBytes(size_t capacity, bool pcm_started, bool chunked) {
    return std::min(capacity, pcm_started && !chunked ? size_t{1024} : size_t{128});
}

// 取走队尾并不等于扬声器断流。仅在确实等不到后续帧时进入恢复缓冲。
inline bool ShouldRebufferPlayback(uint32_t grace_ms, uint32_t waited_ms,
                                   bool empty, bool same_session, bool finished,
                                   bool output_started) {
    return empty && same_session && !finished && output_started && waited_ms >= grace_ms;
}

// 断流初期先保留短时宽容，避免微小调度抖动插入淡入淡出；超过后赶在
// I2S DMA 环播空前写入淡出与静音填充。
inline uint32_t PlaybackUnderrunSilenceTriggerMs(uint32_t grace_ms) {
    return grace_ms == 0 ? 0 : std::min<uint32_t>(grace_ms, 40);
}

// 计算约 5 ms 的线性淡出/淡入样本数，用于消除断流与恢复时的阶跃爆音。
inline size_t PlaybackFadeSamples(int sample_rate) {
    if (sample_rate <= 0) {
        return 0;
    }
    const size_t samples = static_cast<size_t>(sample_rate) * 5 / 1000;
    return std::clamp<size_t>(samples, 16, 240);
}

// 生成断流时的平滑淡出斜坡与静音对齐填充，冲刷 I2S DMA 中的旧零头样本，
// 并使已写出的总字节数对齐到 dma_buffer_bytes 整数倍。
inline void FillUnderrunFadeOutAndPadding(int16_t last_sample, int sample_rate,
                                          size_t current_pcm_bytes,
                                          size_t dma_buffer_bytes,
                                          size_t min_silence_samples,
                                          std::vector<int16_t>& out) {
    out.clear();
    const size_t fade_samples = last_sample != 0 ? PlaybackFadeSamples(sample_rate) : 0;
    for (size_t i = 0; i < fade_samples; ++i) {
        const int32_t scale = static_cast<int32_t>(fade_samples - 1 - i);
        out.push_back(static_cast<int16_t>(
            (static_cast<int32_t>(last_sample) * scale) /
            static_cast<int32_t>(fade_samples)));
    }
    out.insert(out.end(), min_silence_samples, 0);
    if (dma_buffer_bytes >= sizeof(int16_t) &&
        (dma_buffer_bytes % sizeof(int16_t)) == 0) {
        const size_t total_bytes = current_pcm_bytes + out.size() * sizeof(int16_t);
        const size_t remainder = total_bytes % dma_buffer_bytes;
        if (remainder != 0) {
            const size_t padding_samples =
                (dma_buffer_bytes - remainder) / sizeof(int16_t);
            out.insert(out.end(), padding_samples, 0);
        }
    }
}

// 断流恢复后对首块真实 PCM 的开头施加线性淡入，避免从静音直接跳变起音。
inline void ApplyUnderrunFadeIn(int16_t* samples, size_t count, int sample_rate) {
    if (samples == nullptr || count == 0) {
        return;
    }
    const size_t fade = std::min(count, PlaybackFadeSamples(sample_rate));
    if (fade == 0) {
        return;
    }
    for (size_t i = 0; i < fade; ++i) {
        samples[i] = static_cast<int16_t>(
            (static_cast<int32_t>(samples[i]) * static_cast<int32_t>(i)) /
            static_cast<int32_t>(fade));
    }
}

// 计算满足 SILK 重采样最小 1 ms 输入且输出样本数为精确整数的最大可消费样本数，
// 避免整数除法截断引发输出缓冲越界写入或尾样本丢失。
inline size_t ResampleAlignableSamples(size_t available_samples,
                                       int input_rate, int output_rate) {
    if (available_samples == 0 || input_rate <= 0 || output_rate <= 0) {
        return 0;
    }
    if (input_rate == output_rate) {
        return available_samples;
    }
    const size_t min_input = std::max<size_t>(1, static_cast<size_t>(input_rate) / 1000);
    if (available_samples < min_input) {
        return 0;
    }
    const size_t gcd = static_cast<size_t>(std::gcd(input_rate, output_rate));
    const size_t unit = static_cast<size_t>(input_rate) / gcd;
    const size_t aligned = (available_samples / unit) * unit;
    return aligned >= min_input ? aligned : 0;
}
