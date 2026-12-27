#include "provider.hpp"
#include "reading.hpp"

#include <cmath>
#include <fcntl.h>

namespace opentaskman::linux_backend {
using namespace core;

static std::optional<CpuTimes> cpu_times(std::string_view fields, long frequency)
{
    std::uint64_t total = 0, idle = 0, kernel_busy = 0;
    // guest and guest_nice are already included in user and nice.
    for (unsigned i = 0; i < 8; ++i) {
        const auto token = word(fields);
        if (token.empty() && i >= 4)
            break;
        const auto ticks = number(token);
        if (!ticks || *ticks > UINT64_MAX - total)
            return std::nullopt;
        total += *ticks;
        if (i == 3 || i == 4)
            idle += *ticks;
        if (i == 2 || i == 5 || i == 6)
            kernel_busy += *ticks;
    }
    const auto total_ns = tick_duration(total, frequency);
    const auto idle_ns = tick_duration(idle, frequency);
    if (!total_ns || !idle_ns)
        return std::nullopt;
    return CpuTimes{*total_ns, *idle_ns, tick_duration(kernel_busy, frequency)};
}

Reading<CpuInfo> Provider::get_cpu_info()
{
    const auto text = read_file(AT_FDCWD, (proc_root_ + "/stat").c_str());
    if (!text)
        return Reading<CpuInfo>::failure(*text.error());
    CpuInfo info;
    std::string_view lines = *text.value();
    while (!lines.empty()) {
        auto fields = next_line(lines);
        const auto key = word(fields);
        if (key == "cpu")
            info.aggregate = cpu_times(fields, ticks_);
        else if (key.starts_with("cpu")) {
            if (const auto id = number<std::uint32_t>(key.substr(3)))
                info.cores.push_back({*id, cpu_times(fields, ticks_)});
        }
    }
    if (!info.cores.empty())
        info.logical_cpu_count = static_cast<std::uint32_t>(info.cores.size());
    if (!info.aggregate && info.cores.empty())
        return Reading<CpuInfo>::failure({ErrorCode::temporarily_unavailable, "CPU counters unavailable"});
    return measured(std::move(info));
}

struct MemoryFields {
    std::optional<std::uint64_t> total;
    std::optional<std::uint64_t> available;
    std::optional<std::uint64_t> swap_total;
    std::optional<std::uint64_t> swap_free;
};

static Result<MemoryFields> read_memory(const std::string& path)
{
    const auto text = read_file(AT_FDCWD, path.c_str());
    if (!text)
        return Result<MemoryFields>::failure(*text.error());
    MemoryFields output;
    std::string_view lines = *text.value();
    while (!lines.empty()) {
        auto fields = next_line(lines);
        const auto key = word(fields);
        const auto amount = number(word(fields));
        if (!amount || *amount > UINT64_MAX / 1024 || word(fields) != "kB")
            continue;
        const auto bytes = *amount * 1024;
        if (key == "MemTotal:") output.total = bytes;
        else if (key == "MemAvailable:") output.available = bytes;
        else if (key == "SwapTotal:") output.swap_total = bytes;
        else if (key == "SwapFree:") output.swap_free = bytes;
    }
    return Result<MemoryFields>::success(output);
}

Reading<SystemMemoryInfo> Provider::get_memory_info()
{
    const auto fields = read_memory(proc_root_ + "/meminfo");
    if (!fields)
        return Reading<SystemMemoryInfo>::failure(*fields.error());
    const auto& [total, available, swap_total, swap_free] = *fields.value();
    if (!total && !available)
        return Reading<SystemMemoryInfo>::failure({ErrorCode::temporarily_unavailable, "Physical memory counters unavailable"});
    SystemMemoryInfo info{total, available};
    if (total && available && *available <= *total)
        info.physical_used_bytes = *total - *available;
    return measured(info);
}

Reading<SwapInfo> Provider::get_swap_info()
{
    const auto fields = read_memory(proc_root_ + "/meminfo");
    if (!fields)
        return Reading<SwapInfo>::failure(*fields.error());
    const auto& parsed = *fields.value();
    if (!parsed.swap_total && !parsed.swap_free)
        return Reading<SwapInfo>::failure({ErrorCode::temporarily_unavailable, "Swap counters unavailable"});
    SwapInfo info{parsed.swap_total};
    if (parsed.swap_total && parsed.swap_free && *parsed.swap_free <= *parsed.swap_total)
        info.used_bytes = *parsed.swap_total - *parsed.swap_free;
    return measured(info);
}

Reading<LoadAverageInfo> Provider::get_load_average()
{
    const auto text = read_file(AT_FDCWD, (proc_root_ + "/loadavg").c_str());
    if (!text)
        return Reading<LoadAverageInfo>::failure(*text.error());
    auto parse_load = [](std::string_view token) -> std::optional<double> {
        const auto value = number<double>(token);
        return value && std::isfinite(*value) && *value >= 0 ? value : std::nullopt;
    };
    std::string_view fields = *text.value();
    LoadAverageInfo info{parse_load(word(fields)), parse_load(word(fields)), parse_load(word(fields))};
    if (!info.one_minute && !info.five_minutes && !info.fifteen_minutes)
        return Reading<LoadAverageInfo>::failure({ErrorCode::temporarily_unavailable, "Load average unavailable"});
    return measured(info);
}

} // namespace opentaskman::linux_backend
