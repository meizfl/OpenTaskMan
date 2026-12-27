#pragma once

#include <optional>
#include <string>

namespace opentaskman::gui {

/** Display metadata for the operating environment visible to OpenTaskMan. */
struct HostInfo {
    std::string os;
    std::string release;
    std::string architecture;
    std::optional<int> logical_cpus;
    std::optional<int> memory_mib;
};

/** Called by the snapshot worker without opening or inspecting SDL windows. */
HostInfo read_host_info();

} // namespace opentaskman::gui
