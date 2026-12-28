#include "native_network.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <ifaddrs.h>
#include <net/if.h>
#ifdef __APPLE__
#include <net/route.h>
#include <sys/sysctl.h>
#endif

#include <cerrno>
#include <cstring>
#include <map>
#include <memory>

namespace opentaskman::platform {
namespace {

using namespace core;

#ifdef __APPLE__
std::map<unsigned, if_data64> traffic_counters()
{
    int mib[] = {CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0};
    std::vector<unsigned char> bytes;
    for (int attempt = 0; attempt < 3; ++attempt) {
        size_t length = 0;
        if (sysctl(mib, 6, nullptr, &length, nullptr, 0) != 0 || !length)
            return {};
        bytes.resize(length);
        if (sysctl(mib, 6, bytes.data(), &length, nullptr, 0) == 0) {
            bytes.resize(length);
            std::map<unsigned, if_data64> rows;
            for (size_t offset = 0; offset + 4 <= bytes.size();) {
                unsigned short record_length{};
                std::memcpy(&record_length, bytes.data() + offset, sizeof(record_length));
                if (record_length < 4 || record_length > bytes.size() - offset)
                    return {};
                if (bytes[offset + 2] == RTM_VERSION && bytes[offset + 3] == RTM_IFINFO2 &&
                    record_length >= sizeof(if_msghdr2)) {
                    if_msghdr2 record{};
                    std::memcpy(&record, bytes.data() + offset, sizeof(record));
                    rows.emplace(record.ifm_index, record.ifm_data);
                }
                offset += record_length;
            }
            return rows;
        }
        if (errno != ENOMEM)
            break;
    }
    return {};
}

#endif

const unsigned char* address_bytes(const sockaddr* address, int family)
{
    if (!address || address->sa_family != family)
        return nullptr;
    if (family == AF_INET && address->sa_len >= sizeof(sockaddr_in))
        return reinterpret_cast<const unsigned char*>(&reinterpret_cast<const sockaddr_in*>(address)->sin_addr);
    if (family == AF_INET6 && address->sa_len >= sizeof(sockaddr_in6))
        return reinterpret_cast<const unsigned char*>(&reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr);
    return nullptr;
}

std::optional<std::uint8_t> prefix_length(const sockaddr* mask, int family)
{
    const auto* bytes = address_bytes(mask, family);
    if (!bytes)
        return {};
    std::uint8_t length = 0;
    bool saw_zero = false;
    for (unsigned i = 0; i < (family == AF_INET ? 4u : 16u); ++i) {
        for (unsigned bit = 128; bit; bit >>= 1) {
            if (!(bytes[i] & bit))
                saw_zero = true;
            else if (saw_zero)
                return {};
            else
                ++length;
        }
    }
    return length;
}

} // namespace

core::Result<core::Sample<std::vector<core::NetworkInterfaceInfo>>> NetworkProvider::list_interfaces()
{
    using Reply = Result<Sample<std::vector<NetworkInterfaceInfo>>>;
    ifaddrs* raw{};
    if (getifaddrs(&raw) != 0) {
        const auto error = std::error_code(errno, std::generic_category());
        const auto code = error == std::errc::permission_denied ? ErrorCode::permission_denied
                                                                : ErrorCode::system_failure;
        return Reply::failure({code, "Could not enumerate network interfaces: " + error.message(), error});
    }
    const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> interfaces(raw, freeifaddrs);
#ifdef __APPLE__
    const auto counters = traffic_counters();
#endif
    std::map<std::string, NetworkInterfaceInfo> by_name;
    for (const auto* item = interfaces.get(); item; item = item->ifa_next) {
        if (!item->ifa_name)
            continue;
        auto& row = by_name[item->ifa_name];
        if (row.id.empty()) {
            const unsigned index = if_nametoindex(item->ifa_name);
            row.id = index ? std::to_string(index) : std::string("name:") + item->ifa_name;
            row.name = item->ifa_name;
            row.operational = (item->ifa_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING);
            row.addresses.emplace();
#ifdef __APPLE__
            if (const auto data = counters.find(index); data != counters.end()) {
                const auto& it = data->second;
                row.counters = NetworkCounters{it.ifi_ibytes, it.ifi_obytes, it.ifi_ipackets, it.ifi_opackets};
                if (it.ifi_baudrate && !(item->ifa_flags & IFF_LOOPBACK))
                    row.link_speed_bps = it.ifi_baudrate;
            }
#endif
        }
        if (!item->ifa_addr)
            continue;
        const int family = item->ifa_addr->sa_family;
        const auto* data = address_bytes(item->ifa_addr, family);
#ifndef __APPLE__
        if (family == AF_LINK && item->ifa_data) {
            const auto& it = *static_cast<const struct if_data*>(item->ifa_data);
            row.counters = NetworkCounters{it.ifi_ibytes, it.ifi_obytes, it.ifi_ipackets, it.ifi_opackets};
            if (it.ifi_baudrate && !(item->ifa_flags & IFF_LOOPBACK))
                row.link_speed_bps = it.ifi_baudrate;
        }
#endif
        char address[INET6_ADDRSTRLEN];
        if (data && inet_ntop(family, data, address, sizeof(address)))
            row.addresses->push_back({address, prefix_length(item->ifa_netmask, family)});
    }

    std::vector<NetworkInterfaceInfo> rows;
    rows.reserve(by_name.size());
    for (auto& [name, row] : by_name)
        rows.push_back(std::move(row));
    return Reply::success({std::move(rows), std::chrono::steady_clock::now()});
}

} // namespace opentaskman::platform
