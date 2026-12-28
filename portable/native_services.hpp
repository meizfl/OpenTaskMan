#pragma once

#include "opentaskman/core/result.hpp"
#include <cstdint>
#include <vector>

namespace opentaskman::platform {

struct Service {
    std::string name;
    std::uint32_t pid{};
    std::string description;
    std::string state;
    std::string group;
};

using Services = core::Result<std::vector<Service>>;
Services list_services();

#ifdef __linux__
enum class LinuxInit { systemd, openrc, sysv };
std::vector<Service> parse_linux_services(LinuxInit init, const std::string& text);
#endif

} // namespace opentaskman::platform
