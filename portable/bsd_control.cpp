#include "process_control.hpp"

namespace opentaskman::platform {
using namespace core;

namespace {
template<class T> Result<T> unsupported()
{
    return Result<T>::failure({ErrorCode::unsupported, "Process control is unavailable on BSD."});
}
}

Result<CapabilitySet> ProcessControl::get_system_capabilities() { return Result<CapabilitySet>::success({}); }
Result<CapabilitySet> ProcessControl::get_process_capabilities(ProcessId) { return get_system_capabilities(); }
Result<std::optional<ProcessPriority>> ProcessControl::get_priority(ProcessId)
{
    return unsupported<std::optional<ProcessPriority>>();
}
Result<Affinity> ProcessControl::get_affinity(ProcessId) { return unsupported<Affinity>(); }
Result<void> ProcessControl::set_affinity(ProcessId, std::span<const unsigned>) { return unsupported<void>(); }
Result<void> ProcessControl::terminate(ProcessId) { return unsupported<void>(); }
Result<void> ProcessControl::set_priority(ProcessId, ProcessPriority) { return unsupported<void>(); }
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
