#include "native_sessions.hpp"

#include <catch2/catch_test_macros.hpp>
#include <set>
#include <cstdlib>

TEST_CASE("Session discovery distinguishes platform errors and identified session rows")
{
    using opentaskman::core::ErrorCode;
    opentaskman::platform::SessionProvider provider;
    const auto sessions = provider.list_sessions();
    if (!sessions) {
        REQUIRE(sessions.error() != nullptr);
        CHECK_FALSE(sessions.error()->detail.empty());
        const auto code = sessions.error()->code;
        CHECK((code == ErrorCode::unsupported || code == ErrorCode::permission_denied ||
               code == ErrorCode::system_failure));
        return;
    }
    std::set<std::string> ids;
    for (const auto& session : sessions.value()->data) {
        CHECK_FALSE(session.id.empty());
        CHECK(ids.insert(session.id).second);
        if (session.user)
            CHECK_FALSE(session.user->name.empty());
    }
    if (const char* excluded = std::getenv("TASKMGR_EXCLUDED_SESSION_ID"))
        CHECK_FALSE(ids.contains(excluded));
    if (const char* login = std::getenv("TASKMGR_EXPECT_SESSION_ID"))
        CHECK(ids.contains(login));
    const auto users = provider.list_users();
    REQUIRE(users);
    ids.clear();
    for (const auto& user : users.value()->data) {
        CHECK_FALSE(user.id.empty());
        CHECK(ids.insert(user.id).second);
    }
}
