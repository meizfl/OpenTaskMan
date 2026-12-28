#include "process_control.hpp"
#include "bsd_identity.hpp"

#include <cerrno>
#include <climits>
#include <signal.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#if defined(__FreeBSD__) || defined(__DragonFly__)
#include <sys/user.h>
#endif
#include <unistd.h>

namespace opentaskman::platform {
using namespace core;

std::uint64_t bsd_process_start(pid_t pid)
{
#if defined(__NetBSD__)
    kinfo_proc2 info{};
    const int mib[] = {CTL_KERN, KERN_PROC2, KERN_PROC_PID, pid, sizeof(info), 1};
#elif defined(__OpenBSD__)
    kinfo_proc info{};
    const int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid, sizeof(info), 1};
#else
    kinfo_proc info{};
    const int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
#endif
    size_t size = sizeof(info);
    if (sysctl(mib, sizeof(mib) / sizeof(*mib), &info, &size, nullptr, 0) != 0)
        return 0;
    if (size < sizeof(info)) {
        errno = ESRCH;
        return 0;
    }
#if defined(__FreeBSD__)
    const auto [seconds, micros] = info.ki_start;
#elif defined(__DragonFly__)
    const auto [seconds, micros] = info.kp_start;
#else
    const auto seconds = info.p_ustart_sec;
    const auto micros = info.p_ustart_usec;
#endif
    if (seconds <= 0) {
        errno = ENOTSUP;
        return 0;
    }
    return static_cast<std::uint64_t>(seconds) * 1000000 + micros;
}

namespace {
template<class T> Result<T> unsupported()
{
    return Result<T>::failure({ErrorCode::unsupported, "This operation is unavailable on BSD."});
}

Error syscall_error(const char* operation)
{
    const int error = errno;
    const auto code = error == ESRCH ? ErrorCode::process_exited :
                      error == EPERM || error == EACCES ? ErrorCode::permission_denied :
                      error == ENOTSUP ? ErrorCode::unsupported : ErrorCode::system_failure;
    const std::error_code native(error, std::generic_category());
    return {code, std::string(operation) + ": " + native.message(), native};
}

Result<pid_t> validate(ProcessId id)
{
    if (id.pid <= 1 || id.pid > INT_MAX || !id.generation || id.pid == static_cast<unsigned>(getpid()))
        return Result<pid_t>::failure({ErrorCode::invalid_argument, "This process cannot be controlled."});
    const auto pid = static_cast<pid_t>(id.pid);
    const auto start = bsd_process_start(pid);
    if (!start)
        return Result<pid_t>::failure(syscall_error("Cannot read the process identity"));
    if (!id.same_instance({id.pid, start}))
        return Result<pid_t>::failure({ErrorCode::identity_mismatch, "The PID belongs to another process."});
    return Result<pid_t>::success(pid);
}
} // namespace

Result<CapabilitySet> ProcessControl::get_system_capabilities()
{
    CapabilitySet capabilities;
    capabilities.set(Capability::terminate_process, CapabilityStatus::available);
    capabilities.set(Capability::set_process_priority, CapabilityStatus::available);
    return Result<CapabilitySet>::success(capabilities);
}

Result<CapabilitySet> ProcessControl::get_process_capabilities(ProcessId id)
{
    const auto target = validate(id);
    if (!target)
        return Result<CapabilitySet>::failure(*target.error());
    if (kill(*target.value(), 0) == 0)
        return get_system_capabilities();
    if (errno != EPERM)
        return Result<CapabilitySet>::failure(syscall_error("Cannot check process access"));
    CapabilitySet capabilities;
    capabilities.set(Capability::terminate_process, CapabilityStatus::permission_denied);
    capabilities.set(Capability::set_process_priority, CapabilityStatus::permission_denied);
    return Result<CapabilitySet>::success(capabilities);
}

Result<std::optional<ProcessPriority>> ProcessControl::get_priority(ProcessId id)
{
    const auto target = validate(id);
    if (!target)
        return Result<std::optional<ProcessPriority>>::failure(*target.error());
    errno = 0;
    const int value = getpriority(PRIO_PROCESS, *target.value());
    if (errno)
        return Result<std::optional<ProcessPriority>>::failure(syscall_error("Cannot read priority"));
    const auto priority = value >= 10 ? ProcessPriority::low :
                          value > 0 ? ProcessPriority::below_normal :
                          value == 0 ? ProcessPriority::normal :
                          value > -10 ? ProcessPriority::above_normal : ProcessPriority::high;
    return Result<std::optional<ProcessPriority>>::success(priority);
}

Result<void> ProcessControl::terminate(ProcessId id)
{
    const auto target = validate(id);
    if (!target)
        return Result<void>::failure(*target.error());
    if (kill(*target.value(), SIGTERM) != 0)
        return Result<void>::failure(syscall_error("Cannot terminate process"));
    return Result<void>::success();
}

Result<void> ProcessControl::set_priority(ProcessId id, ProcessPriority priority)
{
    int nice = 0;
    switch (priority) {
    case ProcessPriority::low: nice = 10; break;
    case ProcessPriority::below_normal: nice = 5; break;
    case ProcessPriority::normal: break;
    case ProcessPriority::above_normal: nice = -5; break;
    case ProcessPriority::high: nice = -10; break;
    case ProcessPriority::realtime: return unsupported<void>();
    }
    const auto target = validate(id);
    if (!target)
        return Result<void>::failure(*target.error());
    if (setpriority(PRIO_PROCESS, *target.value(), nice) != 0)
        return Result<void>::failure(syscall_error("Cannot change priority"));
    return Result<void>::success();
}

Result<Affinity> ProcessControl::get_affinity(ProcessId) { return unsupported<Affinity>(); }
Result<void> ProcessControl::set_affinity(ProcessId, std::span<const unsigned>) { return unsupported<void>(); }
Result<void> ProcessControl::launch_debugger(ProcessId) { return unsupported<void>(); }
bool ProcessControl::has_debug_channels() { return false; }
bool ProcessControl::can_edit_debug_channels(ProcessId) { return false; }
Result<std::vector<DebugChannel>> ProcessControl::get_debug_channels(ProcessId)
{
    return unsupported<std::vector<DebugChannel>>();
}
Result<DebugChannel> ProcessControl::set_debug_channel(ProcessId, std::string_view, DebugClass, bool)
{
    return unsupported<DebugChannel>();
}

} // namespace opentaskman::platform
