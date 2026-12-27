#include "../process.h"
#include "provider.hpp"

#include <cstdio>

using opentaskman::core::Error;
using opentaskman::core::ErrorCode;
using opentaskman::linux_backend::Provider;

static void describe_error(char* message, std::size_t size, const Error& error)
{
    switch (error.code) {
    case ErrorCode::permission_denied:
        std::snprintf(message, size, "Permission denied: %s", error.detail.c_str());
        break;
    case ErrorCode::process_exited:
    case ErrorCode::identity_mismatch:
        std::snprintf(message, size, "The selected process is no longer available.");
        break;
    default:
        if (error.native_error)
            std::snprintf(message, size, "%s: %s", error.detail.c_str(), error.native_error.message().c_str());
        else
            std::snprintf(message, size, "%s", error.detail.c_str());
        break;
    }
}

bool system_snapshot(Snapshot* snapshot)
{
    Provider backend;
    opentaskman::core::IProcessProvider& processes = backend;
    opentaskman::core::ISystemMetricsProvider& metrics = backend;
    const auto memory = metrics.get_memory_info();
    if (memory) {
        const auto& values = memory.value()->data;
        snapshot->memory_total = values.physical_total_bytes.value_or(0);
        snapshot->memory_used = values.physical_used_bytes.value_or(0);
        snapshot->has_memory_used = values.physical_used_bytes.has_value();
    }
    const auto list = processes.list_processes();
    if (!list) {
        describe_error(snapshot->error, sizeof(snapshot->error), *list.error());
        return false;
    }
    for (const auto& entry : list.value()->data) {
        Process process{};
        process.pid = static_cast<std::uint32_t>(entry.id.pid);
        process.parent_pid = static_cast<std::uint32_t>(entry.parent_pid.value_or(0));
        process.has_identity = entry.id.generation.has_value();
        process.started = entry.id.generation.value_or(0);
        process.owned = entry.owned_by_current_user.value_or(false);
        process.has_cpu = entry.cpu_time.has_value();
        if (entry.cpu_time)
            process.cpu_ns = static_cast<std::uint64_t>(entry.cpu_time->count());
        process.has_rss = entry.resident_memory_bytes.has_value();
        process.rss = entry.resident_memory_bytes.value_or(0);
        std::snprintf(process.name, sizeof(process.name), "%s", entry.name.c_str());
        if (!snapshot_add(snapshot, process))
            return false;
    }

    return true;
}
