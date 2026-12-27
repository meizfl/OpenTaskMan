#pragma once

#include "opentaskman/core/providers.hpp"

#include <string>

namespace opentaskman::linux_backend {

/** Reads Linux process, system and network data. Mount paths are injectable for
 *  fixtures. Interface enumeration always uses the caller's network namespace.
 */
class Provider final : public core::IProcessProvider,
                       public core::ISystemMetricsProvider,
                       public core::INetworkProvider {
public:
    explicit Provider(std::string proc_root = "/proc", std::string sys_root = "/sys");

    core::Result<core::Sample<std::vector<core::ProcessInfo>>> list_processes() override;
    core::Result<core::Sample<core::ProcessInfo>> get_process(core::ProcessId id) override;
    /** Reads stat and ownership without resolving paths, commands or usernames. */
    core::Result<core::Sample<core::ProcessInfo>> inspect_process(core::ProcessId id);


    core::Result<core::Sample<core::CpuInfo>> get_cpu_info() override;
    core::Result<core::Sample<core::SystemMemoryInfo>> get_memory_info() override;
    core::Result<core::Sample<core::SwapInfo>> get_swap_info() override;
    core::Result<core::Sample<core::LoadAverageInfo>> get_load_average() override;
    core::Result<core::Sample<std::vector<core::NetworkInterfaceInfo>>> list_interfaces() override;

private:
    core::Result<core::Sample<core::ProcessInfo>> read_one(core::ProcessId id, bool details);

    std::string proc_root_;
    std::string sys_root_;
    long ticks_;
    long page_size_;
};

} // namespace opentaskman::linux_backend
