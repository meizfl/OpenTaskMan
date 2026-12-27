#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wtsapi32.h>

#include "native_sessions.hpp"

#include <memory>

namespace opentaskman::platform {
namespace {

using namespace core;

std::string session_text(DWORD id, WTS_INFO_CLASS field)
{
    wchar_t* raw{};
    DWORD size{};
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, id, field, &raw, &size))
        return {};
    const std::unique_ptr<wchar_t, decltype(&WTSFreeMemory)> text(raw, WTSFreeMemory);
    if (!text || size < sizeof(wchar_t) || !*text)
        return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.get(), -1,
                                          nullptr, 0, nullptr, nullptr);
    if (bytes <= 1)
        return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.get(), -1, result.data(), bytes,
                             nullptr, nullptr))
        return {};
    result.pop_back();
    return result;
}

std::optional<SessionState> session_state(WTS_CONNECTSTATE_CLASS state)
{
    switch (state) {
    case WTSActive: return SessionState::active;
    case WTSConnected: return SessionState::connected;
    case WTSDisconnected: return SessionState::disconnected;
    case WTSIdle: return SessionState::idle;
    default: return std::nullopt;
    }
}

} // namespace

core::Result<SessionSample> SessionProvider::list_sessions()
{
    using Reply = Result<SessionSample>;
    WTS_SESSION_INFOW* raw{};
    DWORD count{};
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &raw, &count)) {
        const auto error = GetLastError();
        const auto native = std::error_code(static_cast<int>(error), std::system_category());
        const auto reason = error == ERROR_ACCESS_DENIED ? ErrorCode::permission_denied :
            error == ERROR_CALL_NOT_IMPLEMENTED || error == ERROR_NOT_SUPPORTED ? ErrorCode::unsupported :
            ErrorCode::system_failure;
        return Reply::failure({reason, "Could not enumerate Windows sessions: " + native.message(), native});
    }
    const std::unique_ptr<WTS_SESSION_INFOW, decltype(&WTSFreeMemory)> sessions(raw, WTSFreeMemory);
    std::vector<SessionInfo> result;
    result.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        const auto& item = sessions.get()[i];
        const auto state = session_state(item.State);
        if (!state)
            continue;
        SessionInfo row{std::to_string(item.SessionId), {}, state};
        auto name = session_text(item.SessionId, WTSUserName);
        if (!name.empty()) {
            const auto domain = session_text(item.SessionId, WTSDomainName);
            auto display = domain.empty() ? name : domain + "\\" + name;
            row.user = UserInfo{display, display};
        }
        result.push_back(std::move(row));
    }
    return Reply::success({std::move(result), std::chrono::steady_clock::now()});
}

} // namespace opentaskman::platform
