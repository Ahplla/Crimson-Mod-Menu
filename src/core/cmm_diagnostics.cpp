#include "core/cmm_diagnostics.h"

#include "core/cmm_log.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

// 本文件：宿主性能诊断实现 —— 帧节拍环形采样、各模组叠加层回调耗时统计、周期聚合与图表推送
// This file: implements host performance diagnostics — ring sampling of frame pacing, per-mod overlay callback timing, periodic aggregation and chart pushes

namespace cmm {
namespace {

// 图表采样最小间隔：避免每帧推送把图表环形缓冲洗成一条直线
// Minimum interval between chart samples so per-frame pushes cannot wash the chart ring buffer into a flat line
constexpr std::uint64_t kChartPushIntervalMs = 250;

// 分位值：按占比取已排序样本中的位置，样本为空时返回零
// Percentile helper reading the sorted sample list by ratio, returning zero when no samples exist
double Percentile(const std::vector<double>& sorted, double ratio) {
    if (sorted.empty()) return 0.0;
    const double position = ratio * static_cast<double>(sorted.size() - 1);
    const auto index = static_cast<std::size_t>(position);
    if (index + 1 >= sorted.size()) return sorted.back();
    const double fraction = position - static_cast<double>(index);
    return sorted[index] + (sorted[index + 1] - sorted[index]) * fraction;
}

} // namespace

Diagnostics& Diagnostics::Instance() {
    static auto* instance = new Diagnostics;
    return *instance;
}

void Diagnostics::SetEnabled(bool enabled) {
    const bool previous = m_enabled.exchange(enabled, std::memory_order_acq_rel);
    if (previous == enabled) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    ResetWindowLocked();
}

bool Diagnostics::Enabled() const noexcept {
    return m_enabled.load(std::memory_order_acquire);
}

void Diagnostics::SetPeriodSeconds(unsigned seconds) {
    const unsigned clamped = std::clamp(seconds, 10u, 600u);
    m_period_seconds.store(clamped, std::memory_order_release);
}

unsigned Diagnostics::PeriodSeconds() const noexcept {
    return m_period_seconds.load(std::memory_order_acquire);
}

void Diagnostics::SetChartSink(std::function<void(float, float, float)> sink) {
    std::lock_guard<std::mutex> lock(m_sink_mutex);
    m_chart_sink = std::move(sink);
}

void Diagnostics::SetOverlaySink(std::function<void(const char*, const char*, float)> sink) {
    std::lock_guard<std::mutex> lock(m_sink_mutex);
    m_overlay_sink = std::move(sink);
}

void Diagnostics::ResetWindowLocked() {
    m_frame_samples.fill(0.0);
    m_frame_sample_count = 0;
    m_frame_sample_next = 0;
    m_frame_worst_ms = 0.0;
    m_layer_count = 0;
    for (auto& layer : m_layers) layer = LayerEntry{};
}

void Diagnostics::Tick(std::uint64_t presented_frame_index, float frame_seconds) {
    if (!m_enabled.load(std::memory_order_acquire)) return;
    m_presented_frames.store(presented_frame_index, std::memory_order_relaxed);

    if (std::isfinite(frame_seconds) && frame_seconds > 0.0f && frame_seconds <= 1.0f) {
        const double milliseconds = static_cast<double>(frame_seconds) * 1000.0;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_frame_samples[m_frame_sample_next] = milliseconds;
        m_frame_sample_next = (m_frame_sample_next + 1) % kFrameSamples;
        if (m_frame_sample_count < kFrameSamples) ++m_frame_sample_count;
        m_frame_worst_ms = std::max(m_frame_worst_ms, milliseconds);
    }

    // 图表采样：有间隔上限地推送平均帧率、平均帧时间与最长帧时间，保持曲线可读
    // Chart sampling pushes the average frame rate, the average frame time and the longest frame time with a spacing
    // limit so the curve stays readable
    static thread_local std::uint64_t s_lastChartPush = 0;
    const std::uint64_t now = GetTickCount64();
    if (s_lastChartPush == 0 || now - s_lastChartPush >= kChartPushIntervalMs) {
        s_lastChartPush = now;
        FrameTimingSummary summary;
        SnapshotFrame(&summary);
        std::function<void(float, float, float)> sink;
        {
            std::lock_guard<std::mutex> lock(m_sink_mutex);
            sink = m_chart_sink;
        }
        if (sink) {
            sink(static_cast<float>(summary.average_fps), static_cast<float>(summary.average_ms),
                 static_cast<float>(summary.maximum_ms));
        }
    }

    // 周期聚合：到达周期后写一次日志并清空窗口，首次调用只记录起点
    // Periodic aggregation writes one log line per period and clears the window; the first call only records the baseline
    const std::int64_t last = m_last_aggregate_tick.load(std::memory_order_acquire);
    if (last == 0) {
        m_last_aggregate_tick.store(static_cast<std::int64_t>(now), std::memory_order_release);
        return;
    }
    const auto period_ms = static_cast<std::int64_t>(PeriodSeconds()) * 1000;
    if (static_cast<std::int64_t>(now) - last >= period_ms) {
        m_last_aggregate_tick.store(static_cast<std::int64_t>(now), std::memory_order_release);
        FlushAggregate("period");
    }
}

void Diagnostics::RecordOverlayCallback(const char* mod_id, const char* layer_id,
                                        std::int64_t elapsed_ticks, std::int64_t ticks_per_second) {
    if (!m_enabled.load(std::memory_order_acquire)) return;
    if (!mod_id || !*mod_id || elapsed_ticks < 0 || ticks_per_second <= 0) return;
    const double milliseconds = static_cast<double>(elapsed_ticks) * 1000.0 / static_cast<double>(ticks_per_second);
    const std::uint64_t now = static_cast<std::uint64_t>(GetTickCount64());
    bool pushSample = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        LayerEntry* entry = FindLayerLocked(mod_id, layer_id ? layer_id : "");
        if (!entry) return;
        ++entry->callbacks;
        entry->last_ms = milliseconds;
        entry->samples[entry->sample_next] = milliseconds;
        entry->sample_next = (entry->sample_next + 1) % kLayerSamples;
        if (entry->sample_count < kLayerSamples) ++entry->sample_count;
        // 每层单独限速：一帧多次回调也不会把曲线洗平
        // Rate limit per layer so several callbacks in one frame cannot wash the curve flat
        if (entry->last_push_tick == 0 || now - entry->last_push_tick >= kChartPushIntervalMs) {
            entry->last_push_tick = now;
            pushSample = true;
        }
    }
    if (!pushSample) return;
    std::function<void(const char*, const char*, float)> sink;
    {
        std::lock_guard<std::mutex> lock(m_sink_mutex);
        sink = m_overlay_sink;
    }
    if (sink) sink(mod_id, layer_id ? layer_id : "", static_cast<float>(milliseconds));
}

Diagnostics::LayerEntry* Diagnostics::FindLayerLocked(const char* mod_id, const char* layer_id) {
    for (std::size_t i = 0; i < m_layer_count; ++i) {
        if (m_layers[i].mod_id == mod_id && m_layers[i].layer_id == layer_id) return &m_layers[i];
    }
    if (m_layer_count >= kLayerCapacity) return nullptr;
    auto& entry = m_layers[m_layer_count++];
    entry = LayerEntry{};
    entry.mod_id = mod_id;
    entry.layer_id = layer_id;
    return &entry;
}

FrameTimingSummary Diagnostics::FrameSummaryLocked() const {
    FrameTimingSummary summary;
    summary.presented_frames = m_presented_frames.load(std::memory_order_relaxed);
    summary.frames = m_frame_sample_count;
    summary.maximum_ms = m_frame_worst_ms;
    if (m_frame_sample_count == 0) return summary;
    double total = 0.0;
    double fastest_ms = m_frame_samples[0];
    double slowest_ms = m_frame_samples[0];
    for (std::size_t i = 0; i < m_frame_sample_count; ++i) {
        const double value = m_frame_samples[i];
        total += value;
        fastest_ms = std::min(fastest_ms, value);
        slowest_ms = std::max(slowest_ms, value);
    }
    summary.average_ms = total / static_cast<double>(m_frame_sample_count);
    summary.average_fps = summary.average_ms > 0.0 ? 1000.0 / summary.average_ms : 0.0;
    summary.minimum_fps = slowest_ms > 0.0 ? 1000.0 / slowest_ms : 0.0;
    summary.maximum_fps = fastest_ms > 0.0 ? 1000.0 / fastest_ms : 0.0;
    return summary;
}

std::vector<OverlayLayerTiming> Diagnostics::OverlaySummaryLocked() const {
    std::vector<OverlayLayerTiming> result;
    result.reserve(m_layer_count);
    for (std::size_t i = 0; i < m_layer_count; ++i) {
        const auto& entry = m_layers[i];
        OverlayLayerTiming timing;
        timing.mod_id = entry.mod_id;
        timing.layer_id = entry.layer_id;
        timing.callbacks = entry.callbacks;
        timing.last_ms = entry.last_ms;
        if (entry.sample_count == 0) {
            result.push_back(std::move(timing));
            continue;
        }
        std::vector<double> sorted(entry.samples.begin(), entry.samples.begin() + static_cast<std::ptrdiff_t>(entry.sample_count));
        std::sort(sorted.begin(), sorted.end());
        timing.min_ms = sorted.front();
        timing.max_ms = sorted.back();
        timing.median_ms = Percentile(sorted, 0.5);
        timing.p95_ms = Percentile(sorted, 0.95);
        result.push_back(std::move(timing));
    }
    return result;
}

void Diagnostics::SnapshotFrame(FrameTimingSummary* out) const {
    if (!out) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    *out = FrameSummaryLocked();
}

void Diagnostics::SnapshotOverlay(std::vector<OverlayLayerTiming>* out) const {
    if (!out) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    *out = OverlaySummaryLocked();
}

void Diagnostics::FlushAggregate(const char* reason) {
    FrameTimingSummary frame;
    std::vector<OverlayLayerTiming> layers;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        frame = FrameSummaryLocked();
        layers = OverlaySummaryLocked();
        ResetWindowLocked();
    }
    LogInfo("diag_window reason=%s period_s=%u presented=%llu frames=%llu avg_fps=%.1f min_fps=%.1f max_fps=%.1f avg_ms=%.2f max_ms=%.2f overlays=%zu",
            reason ? reason : "manual", PeriodSeconds(),
            static_cast<unsigned long long>(frame.presented_frames),
            static_cast<unsigned long long>(frame.frames),
            frame.average_fps, frame.minimum_fps, frame.maximum_fps,
            frame.average_ms, frame.maximum_ms, layers.size());
    for (const auto& layer : layers) {
        LogInfo("diag_overlay mod=%s layer=%s calls=%llu last_ms=%.3f min_ms=%.3f p50_ms=%.3f p95_ms=%.3f max_ms=%.3f",
                layer.mod_id.c_str(), layer.layer_id.c_str(),
                static_cast<unsigned long long>(layer.callbacks),
                layer.last_ms, layer.min_ms, layer.median_ms, layer.p95_ms, layer.max_ms);
    }
}

} // namespace cmm
