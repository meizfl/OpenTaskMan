#include "network_control.hpp"

#include <charconv>
#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>
#else
#include <cerrno>
#include <cstring>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace opentaskman::platform {
core::Result<void> set_interface_up(const core::NetworkInterfaceInfo& adapter, bool up)
{
    using namespace core;
    const auto stale = [] {
        return Result<void>::failure({ErrorCode::stale_data, "The network interface changed. Refresh the list."});
    };
    std::uint64_t id{};
    const auto* end = adapter.id.data() + adapter.id.size();
    const auto parse = std::from_chars(adapter.id.data(), end, id);
    if (parse.ec != std::errc{} || parse.ptr != end || !id)
        return stale();
#ifdef _WIN32
    NET_LUID luid{};
    luid.Value = id;
    MIB_IFROW row{};
    if (ConvertInterfaceLuidToIndex(&luid, &row.dwIndex) != NO_ERROR)
        return stale();
    row.dwAdminStatus = up ? MIB_IF_ADMIN_STATUS_UP : MIB_IF_ADMIN_STATUS_DOWN;
    const auto status = SetIfEntry(&row);
    if (status == NO_ERROR)
        return Result<void>::success();
    const std::error_code error(static_cast<int>(status), std::system_category());
#else
    if (adapter.name.empty() || adapter.name.size() >= IFNAMSIZ ||
        if_nametoindex(adapter.name.c_str()) != id)
        return stale();
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return Result<void>::failure({ErrorCode::system_failure, "Cannot open the network control socket.",
                                     {errno, std::generic_category()}});
    ifreq request{};
    std::memcpy(request.ifr_name, adapter.name.c_str(), adapter.name.size() + 1);
    int status = ioctl(fd, SIOCGIFFLAGS, &request);
    if (status == 0) {
        request.ifr_flags = up ? request.ifr_flags | IFF_UP : request.ifr_flags & ~IFF_UP;
        status = ioctl(fd, SIOCSIFFLAGS, &request);
    }
    const std::error_code error(errno, std::generic_category());
    close(fd);
    if (status == 0)
        return Result<void>::success();
#endif
    const auto code = error == std::errc::permission_denied || error == std::errc::operation_not_permitted
        ? ErrorCode::permission_denied : ErrorCode::system_failure;
    return Result<void>::failure({code, "Cannot change interface state: " + error.message(), error});
}
}
