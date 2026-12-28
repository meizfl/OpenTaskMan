#include "native_sessions.hpp"

#include <set>

namespace opentaskman::platform {

#ifdef OPENTASKMAN_NO_UTMPX
core::Result<SessionSample> SessionProvider::list_sessions()
{
    return core::Result<SessionSample>::failure(
        {core::ErrorCode::unsupported, "Login records are unavailable on this BSD system."});
}
#endif

core::Result<core::Sample<std::vector<core::UserInfo>>> SessionProvider::list_users()
{
    using Reply = core::Result<core::Sample<std::vector<core::UserInfo>>>;
    auto sessions = list_sessions();
    if (!sessions)
        return Reply::failure(*sessions.error());
    std::set<std::string> seen;
    std::vector<core::UserInfo> users;
    for (auto& session : sessions.value()->data)
        if (session.user && seen.insert(session.user->id).second)
            users.push_back(std::move(*session.user));
    return Reply::success({std::move(users), sessions.value()->captured_at});
}

} // namespace opentaskman::platform
