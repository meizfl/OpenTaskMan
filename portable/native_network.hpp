#pragma once

#include "opentaskman/core/providers.hpp"

namespace opentaskman::platform {

#if defined(_WIN32) || defined(__APPLE__) || defined(OPENTASKMAN_BSD)
class NetworkProvider final : public core::INetworkProvider {
public:
    core::Result<core::Sample<std::vector<core::NetworkInterfaceInfo>>> list_interfaces() override;
};
#endif

} // namespace opentaskman::platform
