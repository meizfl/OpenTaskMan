#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0601

#include "native_network.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <algorithm>
#include <memory>
#include <unordered_map>

namespace opentaskman::platform {
namespace {

using namespace core;

Error network_error(const char* operation, DWORD error)
{
    const auto code = error == ERROR_ACCESS_DENIED ? ErrorCode::permission_denied :
        error == ERROR_NOT_SUPPORTED || error == ERROR_CALL_NOT_IMPLEMENTED ? ErrorCode::unsupported :
        error == ERROR_NOT_READY ? ErrorCode::temporarily_unavailable : ErrorCode::system_failure;
    const auto native = std::error_code(static_cast<int>(error), std::system_category());
    return {code, std::string(operation) + ": " + native.message(), native};
}

std::string utf8(const wchar_t* text)
{
    const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, nullptr, 0,
                                          nullptr, nullptr);
    if (bytes <= 1)
        return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, result.data(), bytes,
                             nullptr, nullptr))
        return {};
    result.pop_back();
    return result;
}

std::optional<NetworkAddress> unicast_address(const MIB_UNICASTIPADDRESS_ROW& item)
{
    const auto family = item.Address.si_family;
    char address[INET6_ADDRSTRLEN];
    if (family == AF_INET) {
        if (!InetNtopA(family, &item.Address.Ipv4.sin_addr, address, sizeof(address)))
            return {};
    } else if (family == AF_INET6) {
        if (!InetNtopA(family, &item.Address.Ipv6.sin6_addr, address, sizeof(address)))
            return {};
    } else {
        return {};
    }
    const auto max_prefix = family == AF_INET ? 32 : 128;
    return NetworkAddress{address, item.OnLinkPrefixLength <= max_prefix ?
                                   std::optional{item.OnLinkPrefixLength} : std::nullopt};
}

} // namespace

core::Result<core::Sample<std::vector<core::NetworkInterfaceInfo>>> NetworkProvider::list_interfaces()
{
    using Reply = Result<Sample<std::vector<NetworkInterfaceInfo>>>;
    MIB_IF_TABLE2* raw_interfaces{};
    const auto status = GetIfTable2(&raw_interfaces);
    if (status != NO_ERROR)
        return Reply::failure(network_error("Could not read the Windows interface table", status));
    const std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> table(raw_interfaces, FreeMibTable);

    MIB_UNICASTIPADDRESS_TABLE* raw_addresses{};
    const bool addresses_ok = GetUnicastIpAddressTable(AF_UNSPEC, &raw_addresses) == NO_ERROR;
    const std::unique_ptr<MIB_UNICASTIPADDRESS_TABLE, decltype(&FreeMibTable)>
        addresses(raw_addresses, FreeMibTable);
    std::unordered_map<std::uint64_t, std::vector<NetworkAddress>> addresses_by_id;
    if (addresses_ok && addresses) {
        for (ULONG i = 0; i < addresses->NumEntries; ++i) {
            const auto& item = addresses->Table[i];
            if (auto address = unicast_address(item))
                addresses_by_id[item.InterfaceLuid.Value].push_back(std::move(*address));
        }
    }

    std::vector<NetworkInterfaceInfo> rows;
    rows.reserve(table->NumEntries);
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& item = table->Table[i];
        NetworkInterfaceInfo row;
        row.id = std::to_string(item.InterfaceLuid.Value);
        row.name = utf8(item.Alias);
        if (row.name.empty())
            row.name = utf8(item.Description);
        if (row.name.empty())
            row.name = "Interface " + std::to_string(item.InterfaceIndex);
        if (item.OperStatus != IfOperStatusUnknown)
            row.operational = item.OperStatus == IfOperStatusUp;
        const auto speed = std::max(item.ReceiveLinkSpeed, item.TransmitLinkSpeed);
        if (speed && speed != UINT64_MAX && item.Type != IF_TYPE_SOFTWARE_LOOPBACK)
            row.link_speed_bps = speed;
        row.counters = NetworkCounters{item.InOctets, item.OutOctets,
            item.InUcastPkts + item.InNUcastPkts, item.OutUcastPkts + item.OutNUcastPkts};
        if (addresses_ok)
            row.addresses = std::move(addresses_by_id[item.InterfaceLuid.Value]);
        rows.push_back(std::move(row));
    }
    return Reply::success({std::move(rows), std::chrono::steady_clock::now()});
}

} // namespace opentaskman::platform
