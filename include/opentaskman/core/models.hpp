#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace opentaskman::core {

/** Identifies a process within one provider instance and PID namespace.
 *  The generation is an opaque creation token. Absence means the PID alone is known.
 */
struct ProcessId {
    std::uint64_t pid; ///< OS process identifier.
    std::optional<std::uint64_t> generation{}; ///< Opaque creation token, including zero when supplied.

    /** True only when both PID and known generation match. */
    [[nodiscard]] constexpr bool same_instance(const ProcessId& other) const noexcept
    {
        return pid == other.pid && generation.has_value() && generation == other.generation;
    }
};

/** Portable subset of process states. An empty field denotes an unknown state. */
enum class ProcessState { running, sleeping, blocked, stopped, zombie };

/** Relative scheduling requests. The provider documents the native mapping. */
enum class ProcessPriority { low, below_normal, normal, above_normal, high, realtime };

/** UTF-8 process metadata. CPU percentage is relative to one logical CPU and may exceed 100. */
struct ProcessInfo {
    ProcessId id; ///< Identity in the collecting provider.
    std::string name; ///< Display name.
    std::optional<std::uint64_t> parent_pid{}; ///< Parent process identifier.
    std::optional<std::string> executable_path{}; ///< Path to the executable image.
    std::optional<std::string> command_line{}; ///< Command line as exposed to the caller.
    std::optional<std::string> username{}; ///< Account name associated with the process.
    std::optional<std::uint64_t> resident_memory_bytes{}; ///< Resident memory, in bytes.
    std::optional<std::uint64_t> virtual_memory_bytes{}; ///< Virtual address space in use or reserved, as reported by the OS.
    std::optional<std::chrono::nanoseconds> cpu_time{}; ///< Cumulative process CPU time.
    std::optional<double> cpu_usage_percent{}; ///< Sampled CPU use in percent of one logical CPU.
    std::optional<std::uint32_t> thread_count{}; ///< Current thread count.
    std::optional<std::chrono::system_clock::time_point> start_time{}; ///< Wall-clock creation time.
    std::optional<ProcessState> state{}; ///< State mapped from the current native state.
    std::optional<bool> owned_by_current_user{}; ///< Effective owner matches the collector, if known.
};

/** Payload and monotonic timestamp from the collecting provider. */
template<class T>
struct Sample {
    T data; ///< Observed payload.
    std::chrono::steady_clock::time_point captured_at; ///< Monotonic observation time.
};

/** Cumulative durations from one counter source. Idle time is a subset of total time. */
struct CpuTimes {
    std::chrono::nanoseconds total; ///< Cumulative total CPU time.
    std::chrono::nanoseconds idle; ///< Cumulative idle CPU time.
    std::optional<std::chrono::nanoseconds> kernel_busy{}; ///< Cumulative non-idle kernel time, when known.
};

/** CPU measurements for one logical processor. ID is local to the provider. */
struct CpuCoreInfo {
    std::uint32_t id; ///< Logical processor identifier.
    std::optional<CpuTimes> times{}; ///< Cumulative times for this processor.
};

/** Aggregate and per-core measurements. Empty cores means none could be reported. */
struct CpuInfo {
    std::optional<CpuTimes> aggregate{}; ///< Cumulative times across the provider’s CPU scope.
    std::optional<std::uint32_t> logical_cpu_count{}; ///< Reported logical processor count.
    std::vector<CpuCoreInfo> cores{}; ///< Available per-processor samples.
};

/** System memory quantities in bytes. Available includes OS-defined reclaimable memory. */
struct SystemMemoryInfo {
    std::optional<std::uint64_t> physical_total_bytes{}; ///< Total physical RAM.
    std::optional<std::uint64_t> physical_available_bytes{}; ///< RAM the OS can make available to applications.
    std::optional<std::uint64_t> physical_used_bytes{}; ///< Physical RAM in use according to the provider.
};

/** Configured and currently used swap or pagefile space, in bytes. */
struct SwapInfo {
    std::optional<std::uint64_t> total_bytes{}; ///< Configured swap capacity.
    std::optional<std::uint64_t> used_bytes{}; ///< Consumed swap capacity.
};

/** OS load averages over 1, 5 and 15 minutes, where supplied. */
struct LoadAverageInfo {
    std::optional<double> one_minute{}; ///< Load over one minute.
    std::optional<double> five_minutes{}; ///< Load over five minutes.
    std::optional<double> fifteen_minutes{}; ///< Load over fifteen minutes.
};

/** Cumulative byte and packet counters. Counters can reset between samples. */
struct NetworkCounters {
    std::optional<std::uint64_t> received_bytes{}; ///< Received bytes.
    std::optional<std::uint64_t> transmitted_bytes{}; ///< Transmitted bytes.
    std::optional<std::uint64_t> received_packets{}; ///< Received packets.
    std::optional<std::uint64_t> transmitted_packets{}; ///< Transmitted packets.
};

/** An IPv4 or IPv6 address in printable notation with an optional CIDR prefix length. */
struct NetworkAddress {
    std::string address; ///< Printable IPv4 or IPv6 address.
    std::optional<std::uint8_t> prefix_length{}; ///< CIDR prefix length, when known.
};

/** UTF-8 interface metadata. Link speed, if known, is expressed in bits per second. */
struct NetworkInterfaceInfo {
    std::string id; ///< Identifier local to the provider.
    std::string name; ///< Interface display name.
    std::optional<bool> operational{}; ///< Whether the link is operational.
    std::optional<std::uint64_t> link_speed_bps{}; ///< Reported link speed in bits per second.
    std::optional<NetworkCounters> counters{}; ///< Traffic counters, when reported.
    std::optional<std::vector<NetworkAddress>> addresses{}; ///< Assigned addresses; an empty list can be a measured result.
};

/** OS-defined user identifier and display name, encoded as UTF-8. */
struct UserInfo {
    std::string id; ///< Provider-local account identifier.
    std::string name; ///< Account display name.
};

/** Portable subset of interactive session states. */
enum class SessionState { active, connected, disconnected, idle };

/** Provider-scoped session identifier and optional associated user. */
struct SessionInfo {
    std::string id; ///< Identifier local to the provider.
    std::optional<UserInfo> user{}; ///< User associated with the session.
    std::optional<SessionState> state{}; ///< Current session state.
};

} // namespace opentaskman::core
