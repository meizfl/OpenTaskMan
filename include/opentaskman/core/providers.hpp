#pragma once

#include "opentaskman/core/capabilities.hpp"
#include "opentaskman/core/models.hpp"
#include "opentaskman/core/result.hpp"

namespace opentaskman::core {

/** Synchronous queries intended for a collection thread. Successful empty lists
 *  mean no accessible entries. Unknown optional fields remain empty.
 */
class IProcessProvider {
public:
    virtual ~IProcessProvider() = default;
    /** Reads a snapshot of processes visible to the caller. */
    virtual Result<Sample<std::vector<ProcessInfo>>> list_processes() = 0;

    /** For a supplied generation, a reused PID must report identity_mismatch. */
    virtual Result<Sample<ProcessInfo>> get_process(ProcessId id) = 0;
};

/** Independent system queries, allowing one metric to fail without losing others. */
class ISystemMetricsProvider {
public:
    virtual ~ISystemMetricsProvider() = default;
    /** Reads aggregate and available per-core CPU counters. */
    virtual Result<Sample<CpuInfo>> get_cpu_info() = 0;
    /** Reads current physical-memory measurements. */
    virtual Result<Sample<SystemMemoryInfo>> get_memory_info() = 0;
    /** Reads swap or pagefile measurements. */
    virtual Result<Sample<SwapInfo>> get_swap_info() = 0;
    /** Reads OS load averages where supported. */
    virtual Result<Sample<LoadAverageInfo>> get_load_average() = 0;
};

/** Reads network counters and interface metadata. Rates are derived from samples. */
class INetworkProvider {
public:
    virtual ~INetworkProvider() = default;
    /** Reads currently visible network interfaces. */
    virtual Result<Sample<std::vector<NetworkInterfaceInfo>>> list_interfaces() = 0;
};

/** User and session queries have separate support and permission requirements. */
class IUserSessionProvider {
public:
    virtual ~IUserSessionProvider() = default;
    /** Lists user accounts visible to this provider. */
    virtual Result<Sample<std::vector<UserInfo>>> list_users() = 0;
    /** Lists sessions visible to this provider. */
    virtual Result<Sample<std::vector<SessionInfo>>> list_sessions() = 0;
};

/** Process changes require a generation and must validate it immediately before
 *  acting. On success the OS accepted the request. The target may still be running.
 */
class IProcessController {
public:
    virtual ~IProcessController() = default;
    /** Requests termination of the identified process. */
    virtual Result<void> terminate(ProcessId id) = 0;
    /** Requests a relative scheduling priority for the identified process. */
    virtual Result<void> set_priority(ProcessId id, ProcessPriority priority) = 0;
};

/** Reports current access per feature. A process report supplements system capabilities
 *  and must report lookup or identity errors for an invalid or obsolete target.
 */
class ICapabilityProvider {
public:
    virtual ~ICapabilityProvider() = default;
    /** Reports system-wide support and access for the current caller. */
    virtual Result<CapabilitySet> get_system_capabilities() = 0;
    /** Reports observed feature access for the specified process. */
    virtual Result<CapabilitySet> get_process_capabilities(ProcessId id) = 0;
};

} // namespace opentaskman::core
