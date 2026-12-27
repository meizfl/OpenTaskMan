#include "performance_history.hpp"

#include <cmath>
#include <utility>

namespace opentaskman::gui {
namespace {

std::optional<double> cpu_usage(const CpuReading& current, const CpuReading* previous)
{
    if (current.percent && std::isfinite(*current.percent) &&
        *current.percent >= 0 && *current.percent <= 100)
        return current.percent;
    if (!current.counters || !previous || !previous->counters)
        return std::nullopt;
    const auto [total, idle, kernel] = *current.counters;
    const auto [before_total, before_idle, before_kernel] = *previous->counters;
    if (total <= before_total || idle < before_idle || idle > total || before_idle > before_total)
        return std::nullopt;
    const auto elapsed = total - before_total;
    const auto idle_elapsed = idle - before_idle;
    if (idle_elapsed > elapsed)
        return std::nullopt;
    return 100.0 * static_cast<double>(elapsed - idle_elapsed) / static_cast<double>(elapsed);
}

std::optional<double> kernel_usage(const CpuReading& current, const CpuReading* previous,
                                   std::optional<double> busy)
{
    if (!busy)
        return std::nullopt;
    if (current.kernel_percent && std::isfinite(*current.kernel_percent) &&
        *current.kernel_percent >= 0 && *current.kernel_percent <= *busy)
        return current.kernel_percent;
    if (!current.counters || !previous || !previous->counters ||
        !current.counters->kernel_busy || !previous->counters->kernel_busy)
        return std::nullopt;
    const auto& now = *current.counters;
    const auto& before = *previous->counters;
    if (now.total <= before.total || *now.kernel_busy < *before.kernel_busy ||
        now.idle > now.total || before.idle > before.total ||
        *now.kernel_busy > now.total - now.idle || *before.kernel_busy > before.total - before.idle)
        return std::nullopt;
    const double usage = 100.0 * static_cast<double>(*now.kernel_busy - *before.kernel_busy) /
                         static_cast<double>(now.total - before.total);
    return usage <= *busy ? std::optional{usage} : std::nullopt;
}

std::optional<double> memory_usage(const core::SystemMemoryInfo& memory)
{
    if (!memory.physical_total_bytes || !memory.physical_used_bytes ||
        !*memory.physical_total_bytes || *memory.physical_used_bytes > *memory.physical_total_bytes)
        return std::nullopt;
    return 100.0 * static_cast<double>(*memory.physical_used_bytes) /
                   static_cast<double>(*memory.physical_total_bytes);
}

} // namespace

void PerformanceHistory::append(PerformanceSample sample, std::chrono::steady_clock::time_point at,
                                std::chrono::milliseconds interval)
{
    if (!points_.empty() && at <= points_.back().at)
        return;

    const auto* previous_cpu = points_.empty() ? nullptr : &latest_.cpu;
    const auto usage = cpu_usage(sample.cpu, previous_cpu);
    PerformancePoint point{at, usage, kernel_usage(sample.cpu, previous_cpu, usage),
                           memory_usage(sample.memory), {}, {}, interval};
    if (sample.cores) {
        core_ids_.clear();
        for (const auto& [id, reading] : *sample.cores) {
            const CpuReading* previous = nullptr;
            if (latest_.cores) {
                const auto it = latest_.cores->find(id);
                if (it != latest_.cores->end())
                    previous = &it->second;
            }
            core_ids_.push_back(id);
            const auto usage = cpu_usage(reading, previous);
            point.cores.emplace(id, usage);
            point.core_kernels.emplace(id, kernel_usage(reading, previous, usage));
        }
    }
    points_.push_back(std::move(point));
    if (points_.size() > capacity)
        points_.pop_front();
    latest_ = std::move(sample);
}

void RefreshSchedule::set_rate(RefreshRate rate, Time now)
{
    rate_ = rate;
    next_ = now + refresh_interval(rate_);
}

void RefreshSchedule::set_paused(bool paused, Time now)
{
    paused_ = paused;
    next_ = now + refresh_interval(rate_);
}

bool RefreshSchedule::due(Time now)
{
    if (paused_ || now < next_)
        return false;
    next_ = now + refresh_interval(rate_);
    return true;
}

} // namespace opentaskman::gui
