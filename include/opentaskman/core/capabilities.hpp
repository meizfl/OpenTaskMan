#pragma once

#include <array>
#include <cstddef>

namespace opentaskman::core {

/** Independently queryable features. The count enumerator is not a feature. */
enum class Capability : std::size_t {
    list_processes,
    inspect_process,
    read_executable_path,
    read_command_line,
    read_process_cpu,
    read_process_memory,
    read_system_cpu,
    read_per_core_cpu,
    read_system_memory,
    read_swap,
    read_load_average,
    list_network_interfaces,
    read_network_addresses,
    read_network_counters,
    list_users,
    list_sessions,
    terminate_process,
    set_process_priority,
    count
};

/** Access observed when capabilities were queried. Availability is advisory. */
enum class CapabilityStatus {
    unknown,
    available,
    unsupported,
    permission_denied,
    temporarily_unavailable
};

/** Unreported capabilities default to unknown, including in per-process reports. */
class CapabilitySet {
public:
    /** Returns the last recorded status of a feature. */
    [[nodiscard]] constexpr CapabilityStatus get(Capability capability) const
    {
        return states_.at(static_cast<std::size_t>(capability));
    }

    /** Updates one feature without changing the other statuses. */
    constexpr void set(Capability capability, CapabilityStatus status)
    {
        states_.at(static_cast<std::size_t>(capability)) = status;
    }

private:
    std::array<CapabilityStatus, static_cast<std::size_t>(Capability::count)> states_{};
};

} // namespace opentaskman::core
