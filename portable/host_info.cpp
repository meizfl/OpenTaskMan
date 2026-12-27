#include "host_info.hpp"

#include <SDL3/SDL.h>
#include <fstream>
#include <string_view>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/utsname.h>
#endif

namespace opentaskman::gui {

#if defined(__linux__)
static std::string linux_description()
{
    std::ifstream release("/etc/os-release");
    if (!release)
        release.open("/usr/lib/os-release");
    std::string line;
    while (std::getline(release, line)) {
        constexpr std::string_view key = "PRETTY_NAME=";
        if (!line.starts_with(key))
            continue;
        auto name = line.substr(key.size());
        if (name.size() >= 2 && (name.front() == '"' || name.front() == '\'') && name.front() == name.back())
            name = name.substr(1, name.size() - 2);
        return name;
    }
    return {};
}
#endif

HostInfo read_host_info()
{
    HostInfo host;
    host.os = SDL_GetPlatform();
    if (const auto cpus = SDL_GetNumLogicalCPUCores(); cpus > 0)
        host.logical_cpus = cpus;
    if (const auto ram = SDL_GetSystemRAM(); ram > 0)
        host.memory_mib = ram;
#ifdef _WIN32
    SYSTEM_INFO system{};
    GetNativeSystemInfo(&system);
    switch (system.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: host.architecture = "x86-64"; break;
    case PROCESSOR_ARCHITECTURE_ARM64: host.architecture = "ARM64"; break;
    case PROCESSOR_ARCHITECTURE_INTEL: host.architecture = "x86"; break;
    case PROCESSOR_ARCHITECTURE_ARM: host.architecture = "ARM"; break;
    }
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (GetVersionExW(&version))
        host.release = std::to_string(version.dwMajorVersion) + "." +
                       std::to_string(version.dwMinorVersion) + " (build " +
                       std::to_string(version.dwBuildNumber) + ")";
#else
    utsname system{};
    if (uname(&system) == 0) {
        host.release = std::string(system.sysname) + " " + system.release;
        host.architecture = system.machine;
    }
#if defined(__linux__)
    if (auto description = linux_description(); !description.empty())
        host.os = std::move(description);
#endif
#endif
    return host;
}

} // namespace opentaskman::gui
