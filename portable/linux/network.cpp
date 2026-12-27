#include "provider.hpp"
#include "reading.hpp"

#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <map>
#include <memory>
#include <net/if.h>

namespace opentaskman::linux_backend {
using namespace core;

static std::map<std::string, NetworkCounters> network_counters(const std::string& path)
{
    std::map<std::string, NetworkCounters> result;
    const auto text = read_file(AT_FDCWD, path.c_str());
    if (!text)
        return result;
    std::string_view lines = *text.value();
    while (!lines.empty()) {
        auto fields = next_line(lines);
        const auto delimiter = fields.rfind(':');
        if (delimiter == fields.npos)
            continue;
        auto key = fields.substr(0, delimiter);
        const std::string name{word(key)};
        fields.remove_prefix(delimiter + 1);
        std::array<std::optional<std::uint64_t>, 10> data{};
        for (auto& field : data)
            field = number(word(fields));
        if (!name.empty() && (data[0] || data[8] || data[1] || data[9]))
            result.emplace(name, NetworkCounters{data[0], data[8], data[1], data[9]});
    }
    return result;
}

static const unsigned char* address_bytes(const sockaddr* address, int family)
{
    if (!address || address->sa_family != family)
        return nullptr;
    if (family == AF_INET)
        return reinterpret_cast<const unsigned char*>(&reinterpret_cast<const sockaddr_in*>(address)->sin_addr);
    if (family == AF_INET6)
        return reinterpret_cast<const unsigned char*>(&reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr);
    return nullptr;
}

static std::optional<std::uint8_t> prefix_length(const unsigned char* mask, unsigned length)
{
    if (!mask)
        return std::nullopt;
    std::uint8_t count = 0;
    bool zero = false;
    for (unsigned i = 0; i < length; ++i) {
        for (unsigned bit = 0x80; bit; bit >>= 1) {
            if (mask[i] & bit) {
                if (zero)
                    return std::nullopt;
                ++count;
            } else {
                zero = true;
            }
        }
    }
    return count;
}

Reading<std::vector<NetworkInterfaceInfo>> Provider::list_interfaces()
{
    ifaddrs* raw = nullptr;
    const int address_error = getifaddrs(&raw) == 0 ? 0 : errno;
    const auto counters = network_counters(proc_root_ + "/net/dev");
    if (address_error && counters.empty())
        return Reading<std::vector<NetworkInterfaceInfo>>::failure(io_error("getifaddrs", address_error));
    std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> addresses(raw, freeifaddrs);
    std::map<std::string, std::vector<NetworkAddress>> interfaces;
    for (const auto* entry = addresses.get(); entry; entry = entry->ifa_next) {
        if (!entry->ifa_name)
            continue;
        auto& assigned = interfaces[entry->ifa_name];
        if (!entry->ifa_addr)
            continue;
        const int family = entry->ifa_addr->sa_family;
        const auto* bytes = address_bytes(entry->ifa_addr, family);
        char address[INET6_ADDRSTRLEN];
        if (bytes && inet_ntop(family, bytes, address, sizeof(address)))
            assigned.push_back({address, prefix_length(address_bytes(entry->ifa_netmask, family),
                                                       family == AF_INET ? 4 : 16)});
    }

    if (address_error) {
        for (const auto& entry : counters)
            interfaces.try_emplace(entry.first);
    }
    std::vector<NetworkInterfaceInfo> result;
    for (auto& [name, assigned] : interfaces) {
        const auto base = sys_root_ + "/class/net/" + name;
        auto index = if_nametoindex(name.c_str());
        if (!index && address_error) {
            const auto ifindex = read_file(AT_FDCWD, (base + "/ifindex").c_str());
            if (ifindex) {
                std::string_view line = *ifindex.value();
                index = number<unsigned>(word(line)).value_or(0);
            }
        }
        if (!index && !address_error)
            continue;
        auto display_name = utf8(name);
        NetworkInterfaceInfo info{index ? std::to_string(index) : "name:" + name,
                                  std::move(display_name)};
        if (!address_error)
            info.addresses = std::move(assigned);
        if (const auto entry = counters.find(name); entry != counters.end())
            info.counters = entry->second;
        const auto state = read_file(AT_FDCWD, (base + "/operstate").c_str());
        if (state) {
            std::string_view line = *state.value();
            const auto value = word(line);
            if (value == "up")
                info.operational = true;
            else if (value == "down" || value == "lowerlayerdown" || value == "notpresent" ||
                     value == "testing" || value == "dormant")
                info.operational = false;
        }
        const auto speed = read_file(AT_FDCWD, (base + "/speed").c_str());
        if (speed) {
            std::string_view line = *speed.value();
            const auto mbps = number(word(line));
            if (mbps && *mbps <= UINT64_MAX / 1'000'000)
                info.link_speed_bps = *mbps * 1'000'000;
        }
        result.push_back(std::move(info));
    }
    return measured(std::move(result));
}

} // namespace opentaskman::linux_backend
