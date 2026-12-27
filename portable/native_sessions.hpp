#pragma once

#include "opentaskman/core/providers.hpp"

namespace opentaskman::platform {

using SessionSample = core::Sample<std::vector<core::SessionInfo>>;

class SessionProvider final : public core::IUserSessionProvider {
public:
    core::Result<SessionSample> list_sessions() override;
    core::Result<core::Sample<std::vector<core::UserInfo>>> list_users() override;
};

} // namespace opentaskman::platform
