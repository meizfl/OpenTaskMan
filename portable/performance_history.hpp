#pragma once

#include "opentaskman/core/models.hpp"

#include <cstddef>
#include <deque>
#include <map>

namespace opentaskman::gui {

/** One cumulative CPU reading. Both counters use the same platform-specific unit. */
struct CpuCounters {
    std::uint64_t total;
    std::uint64_t idle;
    std::optional<std::uint64_t> kernel_busy{};
};

/** An OS can provide cumulative counters or an already calculated usage percentage. */
struct CpuReading {
    std::optional<CpuCounters> counters;
    std::optional<double> percent;
    std::optional<double> kernel_percent{};
};

enum class SwapKind { swap, pagefile };

/** Raw performance measurements from one pass of the collection worker. */
struct PerformanceSample {
    CpuReading cpu;
    std::optional<std::map<std::uint32_t, CpuReading>> cores;
    core::SystemMemoryInfo memory;
    core::SwapInfo swap;
    SwapKind swap_kind{SwapKind::swap};
};

/** Graph values for a single timestamp. An empty percentage is a gap. */
struct PerformancePoint {
    std::chrono::steady_clock::time_point at;
    std::optional<double> cpu;
    std::optional<double> cpu_kernel;
    std::optional<double> memory;
    std::map<std::uint32_t, std::optional<double>> cores;
    std::map<std::uint32_t, std::optional<double>> core_kernels;
    std::chrono::milliseconds interval;
};

/** A bounded, time-ordered history. The last sample is also the baseline for CPU deltas. */
class PerformanceHistory {
public:
    static constexpr std::size_t capacity = 120;

    void append(PerformanceSample sample, std::chrono::steady_clock::time_point at,
                std::chrono::milliseconds interval);

    [[nodiscard]] const std::deque<PerformancePoint>& points() const noexcept { return points_; }
    [[nodiscard]] const PerformanceSample& latest() const noexcept { return latest_; }
    /** Last known set of logical CPUs, retained across a temporarily missing topology. */
    [[nodiscard]] const std::vector<std::uint32_t>& core_ids() const noexcept { return core_ids_; }

private:
    std::deque<PerformancePoint> points_;
    PerformanceSample latest_;
    std::vector<std::uint32_t> core_ids_;
};

enum class RefreshRate { fast, normal, slow, very_slow };

/** Interval between periodic requests. Manual refresh and pause are independent. */
[[nodiscard]] constexpr std::chrono::milliseconds refresh_interval(RefreshRate rate)
{
    using namespace std::chrono_literals;
    switch (rate) {
    case RefreshRate::fast: return 500ms;
    case RefreshRate::slow: return 2s;
    case RefreshRate::very_slow: return 5s;
    case RefreshRate::normal: return 1s;
    }
    return 1s;
}

/** GUI-thread schedule. Missed ticks never queue a burst of catch-up requests. */
class RefreshSchedule {
public:
    using Time = std::chrono::steady_clock::time_point;
    explicit RefreshSchedule(Time now = std::chrono::steady_clock::now())
        : next_(now + refresh_interval(rate_)) {}

    [[nodiscard]] RefreshRate rate() const noexcept { return rate_; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    void set_rate(RefreshRate rate, Time now);
    void set_paused(bool paused, Time now);
    [[nodiscard]] bool due(Time now);

private:
    RefreshRate rate_{RefreshRate::normal};
    bool paused_{};
    Time next_;
};

} // namespace opentaskman::gui
