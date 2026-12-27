#include "process_control.hpp"

#include <cerrno>
#include <climits>
#include <libproc.h>
#include <signal.h>
#include <sys/proc_info.h>
#include <unistd.h>

namespace opentaskman::platform {
namespace {
using namespace core;

Error signal_error(int error)
{
    const auto code = error == ESRCH ? ErrorCode::process_exited :
                      error == EPERM || error == EACCES ? ErrorCode::permission_denied :
                      ErrorCode::system_failure;
    return {code, "Could not signal the process", {error, std::generic_category()}};
}

Result<pid_t> validate(ProcessId id)
{
    if (id.pid <= 1 || id.pid > INT_MAX || id.pid == static_cast<std::uint64_t>(getpid()) || !id.generation)
        return Result<pid_t>::failure({ErrorCode::invalid_argument, "This process cannot be controlled here."});
    const auto pid = static_cast<pid_t>(id.pid);
    proc_bsdinfo info{};
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, static_cast<int>(sizeof(info))) != static_cast<int>(sizeof(info)))
        return Result<pid_t>::failure(signal_error(errno));
    const auto started = info.pbi_start_tvsec * UINT64_C(1000000) + info.pbi_start_tvusec;
    if (!id.same_instance({id.pid, started}))
        return Result<pid_t>::failure({ErrorCode::identity_mismatch, "The PID now belongs to a different process."});
    return Result<pid_t>::success(pid);
}
}

Result<CapabilitySet> ProcessControl::get_system_capabilities()
{
    CapabilitySet result;
    result.set(Capability::terminate_process, CapabilityStatus::available);
    result.set(Capability::set_process_priority, CapabilityStatus::unsupported);
    return Result<CapabilitySet>::success(result);
}

Result<CapabilitySet> ProcessControl::get_process_capabilities(ProcessId id)
{
    const auto target = validate(id);
    if (!target)
        return Result<CapabilitySet>::failure(*target.error());
    CapabilitySet result;
    result.set(Capability::set_process_priority, CapabilityStatus::unsupported);
    if (kill(*target.value(), 0) == 0)
        result.set(Capability::terminate_process, CapabilityStatus::available);
    else if (errno == EPERM)
        result.set(Capability::terminate_process, CapabilityStatus::permission_denied);
    else
        return Result<CapabilitySet>::failure(signal_error(errno));
    return Result<CapabilitySet>::success(result);
}

Result<std::optional<ProcessPriority>> ProcessControl::get_priority(ProcessId)
{
    return Result<std::optional<ProcessPriority>>::failure(
        {ErrorCode::unsupported, "Process priority display is unavailable on macOS."});
}

Result<Affinity> ProcessControl::get_affinity(ProcessId)
{
    return Result<Affinity>::failure({ErrorCode::unsupported, "CPU affinity is unavailable on macOS."});
}

Result<void> ProcessControl::set_affinity(ProcessId, std::span<const unsigned>)
{
    return Result<void>::failure({ErrorCode::unsupported, "CPU affinity is unavailable on macOS."});
}

Result<void> ProcessControl::terminate(ProcessId id)
{
    const auto target = validate(id);
    if (!target)
        return Result<void>::failure(*target.error());
    if (kill(*target.value(), SIGTERM) != 0)
        return Result<void>::failure(signal_error(errno));
    return Result<void>::success();
}

Result<void> ProcessControl::set_priority(ProcessId, ProcessPriority)
{
    return Result<void>::failure({ErrorCode::unsupported, "Changing priority is not implemented on macOS."});
}
bool ProcessControl::has_debug_channels() { return false; }
bool ProcessControl::can_edit_debug_channels(ProcessId) { return false; }

Result<void> ProcessControl::launch_debugger(ProcessId)
{
    return Result<void>::failure({ErrorCode::unsupported, "Launching a debugger is unavailable on macOS."});
}
Result<std::vector<DebugChannel>> ProcessControl::get_debug_channels(ProcessId)
{
    return Result<std::vector<DebugChannel>>::failure({ErrorCode::unsupported, "Wine debug channels require the Windows build running in Wine."});
}

Result<DebugChannel> ProcessControl::set_debug_channel(ProcessId, std::string_view, DebugClass, bool)
{
    return Result<DebugChannel>::failure({ErrorCode::unsupported, "Wine debug channels require the Windows build running in Wine."});
}

} // namespace opentaskman::platform
