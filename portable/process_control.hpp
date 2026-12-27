#pragma once

#include "opentaskman/core/providers.hpp"
#include <span>

namespace opentaskman::platform {

// Bit values match Wine's logging classes.
enum class DebugClass : unsigned char { fixme = 1, err = 2, warn = 4, trace = 8 };

struct DebugChannel {
    std::string name;
    unsigned char flags;
    bool editable;

    [[nodiscard]] bool enabled(DebugClass level) const
    {
        return (flags & static_cast<unsigned char>(level)) != 0;
    }
};

struct Affinity {
    std::vector<unsigned> available;
    std::vector<unsigned> selected;
};

/** Native process operations. Access checks are advisory and never grant rights. */
class ProcessControl final : public core::IProcessController, public core::ICapabilityProvider {
public:
    /** Returns the current portable priority when it maps to a known level. */
    core::Result<std::optional<core::ProcessPriority>> get_priority(core::ProcessId id);
    [[nodiscard]] static bool has_debug_channels();
    [[nodiscard]] bool can_edit_debug_channels(core::ProcessId id);
    /** Starts an interactive local debugger. The debugger checks OS attach permissions. */
    core::Result<void> launch_debugger(core::ProcessId id);
    core::Result<std::vector<DebugChannel>> get_debug_channels(core::ProcessId id);
    core::Result<DebugChannel> set_debug_channel(core::ProcessId id, std::string_view name,
                                                 DebugClass level, bool enabled);
    core::Result<Affinity> get_affinity(core::ProcessId id);
    core::Result<void> set_affinity(core::ProcessId id, std::span<const unsigned> cpus);
    core::Result<void> terminate(core::ProcessId id) override;
    core::Result<void> set_priority(core::ProcessId id, core::ProcessPriority priority) override;
    core::Result<core::CapabilitySet> get_system_capabilities() override;
    core::Result<core::CapabilitySet> get_process_capabilities(core::ProcessId id) override;
};

} // namespace opentaskman::platform
