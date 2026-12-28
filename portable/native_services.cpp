#include "native_services.hpp"

#include <algorithm>
#include <memory>
#include <optional>

#ifdef _WIN32
#include <windows.h>
#include <winsvc.h>
#else
#include <SDL3/SDL.h>
#include <charconv>
#include <sstream>
#if defined(__NetBSD__)
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
#endif

namespace opentaskman::platform {
namespace {

Services unavailable(std::string detail)
{
    return Services::failure({core::ErrorCode::temporarily_unavailable, std::move(detail)});
}

#ifdef _WIN32
using ScHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;

std::string utf8(const wchar_t* text)
{
    if (!text || !*text)
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (!size)
        return {};
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
    result.pop_back();
    return result;
}

std::string service_group(SC_HANDLE manager, const wchar_t* name)
{
    ScHandle service(OpenServiceW(manager, name, SERVICE_QUERY_CONFIG), CloseServiceHandle);
    if (!service)
        return {};
    DWORD bytes = 0;
    QueryServiceConfigW(service.get(), nullptr, 0, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !bytes)
        return {};
    std::vector<QUERY_SERVICE_CONFIGW> buffer(bytes / sizeof(QUERY_SERVICE_CONFIGW) + 1);
    if (!QueryServiceConfigW(service.get(), buffer.data(), bytes, &bytes))
        return {};
    return utf8(buffer.front().lpLoadOrderGroup);
}

Services read_native()
{
    ScHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE), CloseServiceHandle);
    if (!manager)
        return unavailable("Cannot open the Windows Service Control Manager.");

    std::vector<Service> rows;
    constexpr DWORD bytes = 256 * 1024;
    std::vector<ENUM_SERVICE_STATUS_PROCESSW> buffer(bytes / sizeof(ENUM_SERVICE_STATUS_PROCESSW) + 1);
    DWORD resume = 0;
    for (;;) {
        DWORD needed = 0, count = 0;
        const DWORD previous = resume;
        const BOOL complete = EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO,
            SERVICE_WIN32, SERVICE_ACTIVE, reinterpret_cast<BYTE*>(buffer.data()),
            bytes, &needed, &count, &resume, nullptr);
        if (!complete && (GetLastError() != ERROR_MORE_DATA || !count || resume == previous))
            return unavailable("Cannot enumerate active Windows services.");
        for (DWORD i = 0; i < count; ++i) {
            const auto& entry = buffer[i];
            const auto& status = entry.ServiceStatusProcess;
            const char* state = "Pending";
            switch (status.dwCurrentState) {
            case SERVICE_RUNNING: state = "Running"; break;
            case SERVICE_PAUSED: state = "Paused"; break;
            case SERVICE_START_PENDING: state = "Starting"; break;
            case SERVICE_STOP_PENDING: state = "Stopping"; break;
            }
            rows.push_back({utf8(entry.lpServiceName), status.dwProcessId,
                            utf8(entry.lpDisplayName), state, service_group(manager.get(), entry.lpServiceName)});
        }
        if (complete)
            return Services::success(std::move(rows));
    }
}
#else

struct CommandOutput {
    std::string text;
    int status;
};

std::optional<CommandOutput> run(const char* const* args, Uint64 timeout = 2500)
{
#if defined(__NetBSD__)
    // Use NetBSD's POSIX launcher directly so service inspection is also
    // available with SDL packages that omit the process backend.
    int pipe_fds[2];
    if (pipe2(pipe_fds, O_CLOEXEC) != 0)
        return std::nullopt;
    const auto input = pipe_fds[0];
    const auto output = pipe_fds[1];
    posix_spawn_file_actions_t actions;
    const int flags = fcntl(input, F_GETFL);
    if (flags == -1 || fcntl(input, F_SETFL, flags | O_NONBLOCK) == -1 ||
        posix_spawn_file_actions_init(&actions) != 0) {
        close(input);
        close(output);
        return std::nullopt;
    }
    pid_t pid{};
    const int error = posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO) ||
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawn(&pid, args[0], &actions, nullptr, const_cast<char* const*>(args), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(output);
    if (error) {
        close(input);
        return std::nullopt;
    }

    CommandOutput result;
    const auto deadline = SDL_GetTicks() + timeout;
    char buffer[4096];
    while (SDL_GetTicks() < deadline && result.text.size() < 4 * 1024 * 1024) {
        const auto count = read(input, buffer, sizeof(buffer));
        if (count > 0) {
            result.text.append(buffer, static_cast<std::size_t>(count));
            continue;
        }
        if (count == 0) {
            int status{};
            if (waitpid(pid, &status, WNOHANG) == pid) {
                close(input);
                result.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
                return result;
            }
        } else if (errno != EAGAIN && errno != EINTR) {
            break;
        }
        SDL_Delay(5);
    }
    close(input);
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {}
    return std::nullopt;
#else
    const auto props = SDL_CreateProperties();
    if (!props)
        return std::nullopt;
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<const char**>(args));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    std::unique_ptr<SDL_Process, decltype(&SDL_DestroyProcess)> process(
        SDL_CreateProcessWithProperties(props), SDL_DestroyProcess);
    SDL_DestroyProperties(props);
    if (!process)
        return std::nullopt;
    const auto deadline = SDL_GetTicks() + timeout;
    auto* stream = SDL_GetProcessOutput(process.get());
    CommandOutput result;
    char buffer[4096];
    while (stream && SDL_GetTicks() < deadline && result.text.size() < 4 * 1024 * 1024) {
        const auto count = SDL_ReadIO(stream, buffer, sizeof(buffer));
        result.text.append(buffer, count);
        const auto status = SDL_GetIOStatus(stream);
        if (status == SDL_IO_STATUS_ERROR)
            break;
        if (status == SDL_IO_STATUS_EOF && SDL_WaitProcess(process.get(), false, &result.status))
            return result;
        if (!count)
            SDL_Delay(10);
    }
    SDL_KillProcess(process.get(), true);
    SDL_WaitProcess(process.get(), true, nullptr);
    return std::nullopt;
#endif
}

std::uint32_t pid_of(const std::string& value)
{
    std::uint32_t pid{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), pid);
    return error == std::errc{} && end == value.data() + value.size() ? pid : 0;
}

#if defined(__linux__)
} // namespace

std::vector<Service> parse_linux_services(LinuxInit init, const std::string& text)
{
    std::vector<Service> rows;
    if (init == LinuxInit::systemd) {
        std::istringstream lines(text + "\n");
        Service entry;
        std::string active;
        for (std::string line; std::getline(lines, line);) {
            if (line.empty()) {
                if (!entry.name.empty() && (active == "active" || active == "activating" ||
                                            active == "reloading" || active == "deactivating"))
                    rows.push_back(std::move(entry));
                entry = {};
                active.clear();
                continue;
            }
            const auto split = line.find('=');
            if (split == std::string::npos)
                continue;
            const auto key = line.substr(0, split);
            const auto value = line.substr(split + 1);
            if (key == "Id") entry.name = value;
            else if (key == "MainPID") entry.pid = pid_of(value);
            else if (key == "Description") entry.description = value;
            else if (key == "ActiveState") active = value;
            else if (key == "SubState") entry.state = value;
            else if (key == "Slice") entry.group = value;
        }
    } else if (init == LinuxInit::openrc) {
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);) {
            std::istringstream fields(line);
            std::string name;
            const auto bracket = line.find('[');
            if (bracket == std::string::npos || !(fields >> name))
                continue;
            std::istringstream status(line.substr(bracket + 1));
            std::string state;
            if (status >> state && (state == "started" || state == "started]"))
                rows.push_back({name, 0, {}, "Running", "OpenRC"});
        }
    } else {
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);) {
            std::istringstream fields(line);
            char open, state, close;
            std::string name;
            if (fields >> open >> state >> close >> name && open == '[' && state == '+' && close == ']')
                rows.push_back({name, 0, {}, "Running", "SysV"});
        }
    }
    return rows;
}

namespace {

Services read_native()
{
    SDL_PathInfo path_info{};
    if (SDL_GetPathInfo("/run/systemd/system", &path_info)) {
        const char* args[] = {"/usr/bin/systemctl", "--system", "--no-pager", "--no-ask-password",
            "show", "-p", "Id,MainPID,Description,ActiveState,SubState,Slice", "*.service", nullptr};
        const auto output = run(args);
        if (!output || output->status)
            return unavailable("Cannot read active systemd services.");
        return Services::success(parse_linux_services(LinuxInit::systemd, output->text));
    } else if (SDL_GetPathInfo("/run/openrc/softlevel", &path_info) ||
               SDL_GetPathInfo("/lib/rc/init.d/softlevel", &path_info)) {
        const char* args[] = {"rc-status", "--nocolor", "--servicelist", nullptr};
        const auto output = run(args);
        if (!output || output->status)
            return unavailable("Cannot read OpenRC service status.");
        return Services::success(parse_linux_services(LinuxInit::openrc, output->text));
    } else if (SDL_GetPathInfo("/etc/init.d", &path_info)) {
        const char* args[] = {"/usr/sbin/service", "--status-all", nullptr};
        const auto output = run(args, 4000);
        if (!output || output->status)
            return unavailable("Cannot read SysV service status.");
        return Services::success(parse_linux_services(LinuxInit::sysv, output->text));
    } else {
        return Services::failure({core::ErrorCode::unsupported, "No supported Linux service manager detected."});
    }
}

#elif defined(__APPLE__)
Services read_native()
{
    const char* login_args[] = {"/bin/launchctl", "list", nullptr};
    const char* system_args[] = {"/bin/launchctl", "print", "system", nullptr};
    const auto login = run(login_args);
    const auto system = run(system_args);
    std::vector<Service> rows;
    auto read_jobs = [&rows](std::istringstream& lines, const char* group, bool system_domain) {
        bool in_services = !system_domain;
        for (std::string line; std::getline(lines, line);) {
            std::istringstream fields(line);
            std::string pid, status, label;
            if (!(fields >> pid))
                continue;
            if (!in_services) {
                if (pid == "services" && fields >> status >> label && status == "=" && label == "{")
                    in_services = true;
                continue;
            }
            if (system_domain && pid == "}")
                break;
            if (fields >> status >> label) {
                if (const auto id = pid_of(pid))
                    rows.push_back({label, id, {}, "Running", group});
            }
        }
        return in_services;
    };
    bool readable = false;
    if (login && login->status == 0) {
        std::istringstream lines(login->text);
        readable = read_jobs(lines, "login", false);
    }
    if (system && system->status == 0) {
        std::istringstream lines(system->text);
        readable |= read_jobs(lines, "system", true);
    }
    if (!readable)
        return unavailable("Cannot read launchd jobs.");
    return Services::success(std::move(rows));
}

#elif defined(__OpenBSD__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
Services read_native()
{
#if defined(__OpenBSD__)
    // Listing the "started" category requires root. Individual checks can
    // succeed for an ordinary user when the service exposes its status.
    const char* args[] = {"/usr/sbin/rcctl", "ls", "all", nullptr};
    const char* group = "rcctl";
#elif !defined(__NetBSD__)
    const char* args[] = {"/usr/sbin/service", "-e", nullptr};
    const char* group = "rc.d";
#endif
    std::vector<std::string> candidates;
#ifdef __NetBSD__
    // rc.d is the base-system registry. Inspect scripts directly because the
    // service wrapper can require access to the boot-time configuration.
    const char* group = "rc.d";
    std::error_code error;
    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator item("/etc/rc.d", error);
         !error && item != end; item.increment(error)) {
        const auto info = item->status(error);
        if (!error && std::filesystem::is_regular_file(info) &&
            (info.permissions() & std::filesystem::perms::others_exec) != std::filesystem::perms::none)
            candidates.push_back(item->path().string());
        error.clear();
    }
    if (error)
        return unavailable("Cannot read the NetBSD rc.d registry: " + error.message());
#else
    const auto output = run(args);
    if (!output || output->status)
        return unavailable("Cannot enumerate BSD services.");
    std::istringstream paths(output->text);
    for (std::string path; std::getline(paths, path);)
        candidates.push_back(std::move(path));
#endif
    std::vector<Service> rows;
    const auto deadline = SDL_GetTicks() + 4000;
    for (const auto& path : candidates) {
        const auto slash = path.find_last_of('/');
        const auto name = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (name.empty() || name.front() == '-' ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != std::string::npos)
            continue;
        const auto now = SDL_GetTicks();
        if (now >= deadline)
            return unavailable("Timed out checking BSD services.");
#if defined(__OpenBSD__)
        const auto script = "/etc/rc.d/" + name;
        SDL_PathInfo info{};
        if (!SDL_GetPathInfo(script.c_str(), &info))
            continue;
        const char* check[] = {script.c_str(), "check", nullptr};
#elif defined(__NetBSD__)
        const char* check[] = {"/usr/bin/env", "PATH=/sbin:/bin:/usr/sbin:/usr/bin", "HOME=/",
                               "/bin/sh", path.c_str(), "onestatus", nullptr};
#else
        const char* check[] = {args[0], name.c_str(), "status", nullptr};
#endif
        const auto status = run(check, std::min<Uint64>(500, deadline - now));
        if (status && status->status == 0)
            rows.push_back({name, 0, {}, "Running", group});
    }
    return Services::success(std::move(rows));
}

#else
Services read_native()
{
    return Services::failure({core::ErrorCode::unsupported, "No supported service manager."});
}
#endif
#endif

} // namespace

Services list_services()
{
    auto result = read_native();
    if (auto* rows = result.value())
        std::ranges::sort(*rows, {}, &Service::name);
    return result;
}

} // namespace opentaskman::platform
