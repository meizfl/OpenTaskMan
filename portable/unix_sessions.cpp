#include "native_sessions.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <memory>
#ifdef __linux__
#include <dlfcn.h>
#endif
#include <mutex>
#include <set>
#include <utmpx.h>

namespace opentaskman::platform {
namespace {

template<std::size_t Size>
std::string field(const char (&value)[Size])
{
    return std::string(value, strnlen(value, Size));
}

#ifdef __linux__
std::optional<SessionSample> logind_sessions()
{
    using namespace core;
    // The login API is optional so this build also runs on non-systemd distributions.
    static const auto unload = [](void* library) { dlclose(library); };
    static const std::unique_ptr<void, decltype(unload)>
        systemd(dlopen("libsystemd.so.0", RTLD_LOCAL | RTLD_LAZY), unload);
    if (!systemd)
        return std::nullopt;
    using List = int (*)(char***);
    using Query = int (*)(const char*, char**);
    const auto list = reinterpret_cast<List>(dlsym(systemd.get(), "sd_get_sessions"));
    const auto username = reinterpret_cast<Query>(dlsym(systemd.get(), "sd_session_get_username"));
    const auto state = reinterpret_cast<Query>(dlsym(systemd.get(), "sd_session_get_state"));
    const auto classification = reinterpret_cast<Query>(dlsym(systemd.get(), "sd_session_get_class"));
    if (!list || !username || !state)
        return std::nullopt;

    struct SessionNames {
        char** names{};
        ~SessionNames()
        {
            if (!names)
                return;
            for (auto item = names; *item; ++item)
                std::free(*item);
            std::free(names);
        }
    } ids;
    const auto count = list(&ids.names);
    if (count <= 0 || !ids.names)
        return std::nullopt;
    const auto query = [](Query call, const char* id) {
        char* value{};
        const auto status = call(id, &value);
        const std::unique_ptr<char, decltype(&std::free)> owned(value, std::free);
        return status >= 0 && value ? std::string(value) : std::string{};
    };

    std::vector<SessionInfo> result;
    result.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const auto* id = ids.names[i];
        const auto kind = classification ? query(classification, id) : std::string{};
        if (kind == "manager" || kind == "manager-early")
            continue;
        const auto current = query(state, id);
        if (current == "closing")
            continue;
        SessionInfo row{id};
        const auto user = query(username, id);
        if (!user.empty())
            row.user = UserInfo{user, user};
        if (current == "active")
            row.state = SessionState::active;
        else if (current == "online")
            row.state = SessionState::connected;
        result.push_back(std::move(row));
    }
    return SessionSample{std::move(result), std::chrono::steady_clock::now()};
}
#endif

} // namespace

core::Result<SessionSample> SessionProvider::list_sessions()
{
    using namespace core;
    using Reply = Result<SessionSample>;
#ifdef __linux__
    if (auto result = logind_sessions())
        return Reply::success(std::move(*result));
#endif
    static std::mutex utmp_mutex;
    const std::lock_guard lock(utmp_mutex);
    setutxent();
    struct CloseUtmp {
        ~CloseUtmp() { endutxent(); }
    } close_file;

    std::vector<SessionInfo> result;
    std::set<std::string> seen;
    for (;;) {
        errno = 0;
        const auto* entry = getutxent();
        if (!entry) {
            if (errno && errno != ESRCH) {
                const auto error = std::error_code(errno, std::generic_category());
                const auto reason = error == std::errc::no_such_file_or_directory ? ErrorCode::unsupported :
                    error == std::errc::permission_denied ? ErrorCode::permission_denied : ErrorCode::system_failure;
                return Reply::failure({reason, "Login records are unavailable: " + error.message(), error});
            }
            break;
        }
        if (entry->ut_type != USER_PROCESS)
            continue;
        auto name = field(entry->ut_user);
        auto id = field(entry->ut_line);
        if (name.empty())
            continue;
        if (id.empty())
            id = field(entry->ut_id);
        if (id.empty())
            id = std::to_string(entry->ut_pid);
        if (seen.insert(id).second)
            result.push_back({std::move(id), UserInfo{name, name}, std::nullopt});
    }
    return Reply::success({std::move(result), std::chrono::steady_clock::now()});
}

} // namespace opentaskman::platform
