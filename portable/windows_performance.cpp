#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0601
#include "performance_history.hpp"

#include <windows.h>
#include <winternl.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cwchar>
#include <functional>
#include <memory>
#include <utility>

namespace opentaskman::gui {
namespace {

std::vector<std::uint32_t> logical_processors()
{
    std::vector<std::uint32_t> ids;
    DWORD size = 0;
    GetLogicalProcessorInformationEx(RelationGroup, nullptr, &size);
    if (size) {
        std::vector<unsigned char> buffer(size);
        auto* info = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
        if (GetLogicalProcessorInformationEx(RelationGroup, info, &size)) {
            for (WORD group = 0; group < info->Group.ActiveGroupCount; ++group) {
                KAFFINITY mask = info->Group.GroupInfo[group].ActiveProcessorMask;
                for (std::uint32_t bit = 0; mask; ++bit, mask >>= 1) {
                    if (mask & 1)
                        ids.push_back(static_cast<std::uint32_t>(group) * 64 + bit);
                }
            }
            return ids;
        }
    }
    for (WORD group = 0; group < GetActiveProcessorGroupCount(); ++group) {
        const auto count = GetActiveProcessorCount(group);
        for (DWORD processor = 0; processor < count; ++processor)
            ids.push_back(static_cast<std::uint32_t>(group) * 64 + processor);
    }
    return ids;
}

class ProcessorQuery {
public:
    ~ProcessorQuery() { close(); }

    void sample(PerformanceSample& sample)
    {
        auto ids = logical_processors();
        if (!query_ || ids != ids_)
            open(std::move(ids));
        if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS)
            return;
        sample.cpu.percent = value(total_.busy);
        sample.cpu.kernel_percent = value(total_.kernel);
        if (!cores_.empty()) {
            auto& cores = sample.cores.emplace();
            for (const auto& [id, counter] : cores_)
                cores[id] = {.counters = {}, .percent = value(counter.busy),
                             .kernel_percent = value(counter.kernel)};
        }
    }

private:
    struct Counters {
        PDH_HCOUNTER busy{};
        PDH_HCOUNTER kernel{};
    };

    void close()
    {
        if (query_)
            PdhCloseQuery(query_);
        query_ = nullptr;
        total_ = {};
        cores_.clear();
    }

    void open(std::vector<std::uint32_t> ids)
    {
        close();
        ids_ = std::move(ids);
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS)
            return;
        total_ = {add(L"\\Processor Information(_Total)\\% Processor Time"),
                  add(L"\\Processor Information(_Total)\\% Privileged Time")};
        const bool one_group = GetActiveProcessorGroupCount() <= 1;
        if (!total_.busy && one_group)
            total_ = {add(L"\\Processor(_Total)\\% Processor Time"),
                      add(L"\\Processor(_Total)\\% Privileged Time")};

        for (const auto id : ids_) {
            wchar_t path[128];
            std::swprintf(path, 128, L"\\Processor Information(%u,%u)\\%% Processor Time", id / 64, id % 64);
            Counters counters{add(path), nullptr};
            if (counters.busy) {
                std::swprintf(path, 128, L"\\Processor Information(%u,%u)\\%% Privileged Time", id / 64, id % 64);
                counters.kernel = add(path);
            } else if (one_group) {
                std::swprintf(path, 128, L"\\Processor(%u)\\%% Processor Time", id);
                counters.busy = add(path);
                if (counters.busy) {
                    std::swprintf(path, 128, L"\\Processor(%u)\\%% Privileged Time", id);
                    counters.kernel = add(path);
                }
            }
            if (counters.busy)
                cores_.emplace_back(id, counters);
        }
    }

    PDH_HCOUNTER add(const wchar_t* path) const
    {
        PDH_HCOUNTER counter = nullptr;
        return PdhAddEnglishCounterW(query_, path, 0, &counter) == ERROR_SUCCESS ? counter : nullptr;
    }

    static std::optional<double> value(PDH_HCOUNTER counter)
    {
        PDH_FMT_COUNTERVALUE reading{};
        if (!counter || PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &reading) != ERROR_SUCCESS ||
            (reading.CStatus != PDH_CSTATUS_VALID_DATA && reading.CStatus != PDH_CSTATUS_NEW_DATA) ||
            !std::isfinite(reading.doubleValue) || reading.doubleValue < 0 || reading.doubleValue > 100)
            return std::nullopt;
        return reading.doubleValue;
    }

    PDH_HQUERY query_{};
    Counters total_{};
    std::vector<std::uint32_t> ids_;
    std::vector<std::pair<std::uint32_t, Counters>> cores_;
};

// Compatibility fallback for single-group systems lacking the English PDH counters.
void read_native_cpu_times(PerformanceSample& output)
{
    if (GetActiveProcessorGroupCount() != 1)
        return;
    const auto ids = logical_processors();
    if (ids.empty() || ids.size() > 64)
        return;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll)
        return;
    const auto address = GetProcAddress(ntdll, "NtQuerySystemInformation");
    if (!address)
        return;
    const auto query = std::bit_cast<decltype(&NtQuerySystemInformation)>(address);
    std::vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> times(ids.size());
    const auto bytes = static_cast<ULONG>(times.size() * sizeof(times.front()));
    ULONG returned = 0;
    if (query(SystemProcessorPerformanceInformation, times.data(), bytes, &returned) < 0 ||
        returned != bytes)
        return;
    if (!output.cores)
        output.cores.emplace();
    for (std::size_t i = 0; i < times.size(); ++i) {
        const auto idle = times[i].IdleTime.QuadPart;
        const auto kernel = times[i].KernelTime.QuadPart;
        const auto user = times[i].UserTime.QuadPart;
        if (idle >= 0 && kernel >= idle && user >= 0)
            (*output.cores)[ids[i]].counters = CpuCounters{
                static_cast<std::uint64_t>(kernel) + static_cast<std::uint64_t>(user),
                static_cast<std::uint64_t>(idle), static_cast<std::uint64_t>(kernel - idle)};
    }
}

struct PagefilePages {
    std::uint64_t total{};
    std::uint64_t used{};
};

BOOL CALLBACK add_pagefile(void* context, PENUM_PAGE_FILE_INFORMATION info, LPCWSTR)
{
    auto& pages = *static_cast<PagefilePages*>(context);
    if (info->TotalInUse > info->TotalSize ||
        info->TotalSize > UINT64_MAX - pages.total || info->TotalInUse > UINT64_MAX - pages.used)
        return FALSE;
    pages.total += info->TotalSize;
    pages.used += info->TotalInUse;
    return TRUE;
}

} // namespace

static void sample_windows(ProcessorQuery& query, PerformanceSample& output)
{
    if (GetActiveProcessorGroupCount() > 1)
        output.cpu.counters.reset(); // GetSystemTimes covers only the calling thread's group.
    query.sample(output);
    if (!output.cores || std::none_of(output.cores->begin(), output.cores->end(),
                                      [](const auto& core) { return core.second.percent.has_value(); }))
        read_native_cpu_times(output);

    output.swap_kind = SwapKind::pagefile;
    PagefilePages pages;
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    if (system.dwPageSize && EnumPageFilesW(add_pagefile, &pages) &&
        pages.total <= UINT64_MAX / system.dwPageSize) {
        output.swap.total_bytes = pages.total * system.dwPageSize;
        output.swap.used_bytes = pages.used * system.dwPageSize;
    }
}

std::function<void(PerformanceSample&)> make_windows_performance()
{
    return [query = std::make_shared<ProcessorQuery>()](PerformanceSample& output) {
        sample_windows(*query, output);
    };
}

} // namespace opentaskman::gui
