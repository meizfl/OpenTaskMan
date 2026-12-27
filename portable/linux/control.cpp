#include "../process_control.hpp"
#include "provider.hpp"
#include "reading.hpp"

#include <SDL3/SDL.h>

#include <cerrno>
#include <climits>
#include <memory>
#include <fcntl.h>
#include <linux/capability.h>
#include <poll.h>
#include <sched.h>
#include <algorithm>
#include <signal.h>
#include <sys/resource.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace opentaskman::platform {
namespace {

using namespace core;
using linux_backend::Provider;
using linux_backend::io_error;
using linux_backend::next_line;
using linux_backend::number;
using linux_backend::read_file;
using linux_backend::word;

struct Target {
    int fd{-1};
    ProcessId id{};
    Target(int descriptor, ProcessId identity) noexcept : fd(descriptor), id(identity) {}
    Target(Target&& other) noexcept : fd(std::exchange(other.fd, -1)), id(other.id) {}
    ~Target() { if (fd >= 0) close(fd); }
};

Error control_error(const char* operation, int error)
{
    if (error == ENOSYS)
        return {ErrorCode::unsupported, "This Linux kernel does not provide pidfd process control."};
    return io_error(operation, error, true);
}

Result<void> still_running(const Target& target)
{
    pollfd descriptor{target.fd, POLLIN, 0};
    int count;
    do {
        count = poll(&descriptor, 1, 0);
    } while (count < 0 && errno == EINTR);
    if (count < 0)
        return Result<void>::failure(control_error("Could not check process state", errno));
    if (descriptor.revents & (POLLIN | POLLHUP))
        return Result<void>::failure({ErrorCode::process_exited, "The process has already exited."});
    if (count)
        return Result<void>::failure({ErrorCode::temporarily_unavailable, "Process state could not be verified."});
    return Result<void>::success();
}

Result<Target> open_target(ProcessId id)
{
    if (id.pid <= 1 || id.pid > INT_MAX || id.pid == static_cast<std::uint64_t>(getpid()) || !id.generation)
        return Result<Target>::failure({ErrorCode::invalid_argument, "This process cannot be controlled here."});

#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
    const auto fd = static_cast<int>(syscall(SYS_pidfd_open, static_cast<pid_t>(id.pid), 0));
    if (fd < 0)
        return Result<Target>::failure(control_error("Could not open the process", errno));
    Target target{fd, id};

    // Pid in fdinfo is expressed in the PID namespace of this procfs mount.
    const auto info = read_file(AT_FDCWD, ("/proc/self/fdinfo/" + std::to_string(fd)).c_str());
    if (!info)
        return Result<Target>::failure(*info.error());
    std::optional<std::int64_t> procfs_pid;
    std::string_view lines = *info.value();
    while (!lines.empty()) {
        auto line = next_line(lines);
        if (word(line) == "Pid:") {
            procfs_pid = number<std::int64_t>(word(line));
            break;
        }
    }
    if (procfs_pid == -1)
        return Result<Target>::failure({ErrorCode::process_exited, "The process has already exited."});
    if (procfs_pid != static_cast<std::int64_t>(id.pid))
        return Result<Target>::failure({ErrorCode::identity_mismatch, "The process does not match the procfs PID namespace."});

    const auto identity = Provider{}.inspect_process(id);
    if (!identity)
        return Result<Target>::failure(*identity.error());
    const auto live = still_running(target);
    if (!live)
        return Result<Target>::failure(*live.error());
    return Result<Target>::success(std::move(target));
#else
    return Result<Target>::failure(control_error("pidfd_open", ENOSYS));
#endif
}

Result<void> send_signal(const Target& target, int signal)
{
#if defined(SYS_pidfd_send_signal)
    if (syscall(SYS_pidfd_send_signal, target.fd, signal, nullptr, 0) == 0)
        return Result<void>::success();
    return Result<void>::failure(control_error("Could not signal the process", errno));
#else
    (void)target;
    (void)signal;
    return Result<void>::failure(control_error("pidfd_send_signal", ENOSYS));
#endif
}

std::optional<int> nice_value(ProcessPriority priority)
{
    switch (priority) {
    case ProcessPriority::low: return 19;
    case ProcessPriority::below_normal: return 5;
    case ProcessPriority::normal: return 0;
    case ProcessPriority::above_normal: return -5;
    case ProcessPriority::high: return -10;
    case ProcessPriority::realtime: return std::nullopt;
    }
    return std::nullopt;
}

CapabilityStatus priority_access(ProcessId id)
{
    const auto status = read_file(AT_FDCWD, ("/proc/" + std::to_string(id.pid) + "/status").c_str());
    if (!status)
        return CapabilityStatus::unknown;
    std::string_view lines = *status.value();
    while (!lines.empty()) {
        auto line = next_line(lines);
        if (word(line) != "Uid:")
            continue;
        const auto real = number<uid_t>(word(line));
        const auto effective = number<uid_t>(word(line));
        if (!real || !effective)
            break;
        if (*real == geteuid() || *effective == geteuid())
            return CapabilityStatus::available;
#ifdef SYS_capget
        __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
        __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3]{};
        if (syscall(SYS_capget, &header, data) == 0)
            return data[CAP_TO_INDEX(CAP_SYS_NICE)].effective & CAP_TO_MASK(CAP_SYS_NICE) ?
                CapabilityStatus::unknown : CapabilityStatus::permission_denied;
#endif
        break;
    }
    return CapabilityStatus::unknown;
}

} // namespace

Result<CapabilitySet> ProcessControl::get_system_capabilities()
{
    CapabilitySet result;
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
    const int fd = static_cast<int>(syscall(SYS_pidfd_open, getpid(), 0));
    if (fd >= 0) {
        close(fd);
        result.set(Capability::terminate_process, CapabilityStatus::available);
        result.set(Capability::set_process_priority, CapabilityStatus::available);
    } else {
        const auto error = errno;
        const auto status = error == ENOSYS ? CapabilityStatus::unsupported :
                            error == EPERM || error == EACCES ? CapabilityStatus::permission_denied :
                            CapabilityStatus::temporarily_unavailable;
        result.set(Capability::terminate_process, status);
        result.set(Capability::set_process_priority, status);
    }
#else
    result.set(Capability::terminate_process, CapabilityStatus::unsupported);
    result.set(Capability::set_process_priority, CapabilityStatus::unsupported);
#endif
    return Result<CapabilitySet>::success(result);
}

Result<CapabilitySet> ProcessControl::get_process_capabilities(ProcessId id)
{
    const auto target = open_target(id);
    if (!target)
        return Result<CapabilitySet>::failure(*target.error());

    const auto probe = send_signal(*target.value(), 0);
    if (!probe && probe.error()->code == ErrorCode::process_exited)
        return Result<CapabilitySet>::failure(*probe.error());
    CapabilitySet result;
    const auto signal_access = probe ? CapabilityStatus::available :
        probe.error()->code == ErrorCode::permission_denied ? CapabilityStatus::permission_denied :
        probe.error()->code == ErrorCode::unsupported ? CapabilityStatus::unsupported :
        CapabilityStatus::temporarily_unavailable;
    result.set(Capability::terminate_process, signal_access);
    result.set(Capability::set_process_priority, priority_access(id));
    const auto live = still_running(*target.value());
    if (!live)
        return Result<CapabilitySet>::failure(*live.error());
    return Result<CapabilitySet>::success(result);
}

Result<std::optional<ProcessPriority>> ProcessControl::get_priority(ProcessId id)
{
    using PriorityResult = Result<std::optional<ProcessPriority>>;
    const auto target = open_target(id);
    if (!target)
        return PriorityResult::failure(*target.error());
    const int policy = sched_getscheduler(static_cast<pid_t>(id.pid));
    if (policy < 0)
        return PriorityResult::failure(control_error("Could not read the scheduling policy", errno));
    if ((policy & ~SCHED_RESET_ON_FORK) == SCHED_RR || (policy & ~SCHED_RESET_ON_FORK) == SCHED_FIFO) {
        if (const auto live = still_running(*target.value()); !live)
            return PriorityResult::failure(*live.error());
        return PriorityResult::success(ProcessPriority::realtime);
    }
    errno = 0;
    const auto nice = getpriority(PRIO_PROCESS, static_cast<id_t>(id.pid));
    if (errno)
        return PriorityResult::failure(control_error("Could not read process priority", errno));
    if (const auto live = still_running(*target.value()); !live)
        return PriorityResult::failure(*live.error());
    if (nice >= 10)
        return PriorityResult::success(ProcessPriority::low);
    if (nice > 0)
        return PriorityResult::success(ProcessPriority::below_normal);
    if (nice == 0)
        return PriorityResult::success(ProcessPriority::normal);
    if (nice > -10)
        return PriorityResult::success(ProcessPriority::above_normal);
    return PriorityResult::success(ProcessPriority::high);
}

Result<Affinity> ProcessControl::get_affinity(ProcessId id)
{
    const auto target = open_target(id);
    if (!target)
        return Result<Affinity>::failure(*target.error());
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (sched_getaffinity(static_cast<pid_t>(id.pid), sizeof(mask), &mask) != 0)
        return Result<Affinity>::failure(control_error("Could not read CPU affinity", errno));
    if (const auto live = still_running(*target.value()); !live)
        return Result<Affinity>::failure(*live.error());

    Affinity result;
    for (unsigned cpu = 0; cpu < CPU_SETSIZE; ++cpu)
        if (CPU_ISSET(cpu, &mask))
            result.selected.push_back(cpu);
    const auto topology = Provider{}.get_cpu_info();
    result.available = result.selected;
    if (topology) {
        for (const auto& core : topology.value()->data.cores)
            if (core.id < CPU_SETSIZE)
                result.available.push_back(core.id);
    }
    std::sort(result.available.begin(), result.available.end());
    result.available.erase(std::unique(result.available.begin(), result.available.end()), result.available.end());
    return Result<Affinity>::success(std::move(result));
}

Result<void> ProcessControl::set_affinity(ProcessId id, std::span<const unsigned> cpus)
{
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (cpus.empty())
        return Result<void>::failure({ErrorCode::invalid_argument, "Select at least one CPU."});
    for (const auto cpu : cpus) {
        if (cpu >= CPU_SETSIZE)
            return Result<void>::failure({ErrorCode::invalid_argument, "CPU index is outside the supported mask."});
        CPU_SET(cpu, &mask);
    }
    const auto target = open_target(id);
    if (!target)
        return Result<void>::failure(*target.error());
    if (const auto live = still_running(*target.value()); !live)
        return live;
    if (sched_setaffinity(static_cast<pid_t>(id.pid), sizeof(mask), &mask) != 0) {
        if (errno == EINVAL)
            return Result<void>::failure({ErrorCode::invalid_argument, "No selected CPU is allowed by the system or cpuset."});
        return Result<void>::failure(control_error("Could not set CPU affinity", errno));
    }
    cpu_set_t applied;
    CPU_ZERO(&applied);
    if (sched_getaffinity(static_cast<pid_t>(id.pid), sizeof(applied), &applied) != 0)
        return Result<void>::failure(control_error("Could not verify the applied affinity", errno));
    if (const auto live = still_running(*target.value()); !live)
        return live;
    if (!CPU_EQUAL(&mask, &applied))
        return Result<void>::failure({ErrorCode::invalid_argument, "Linux applied only the CPUs permitted by the cpuset."});
    return Result<void>::success();
}

Result<void> ProcessControl::terminate(ProcessId id)
{
    const auto target = open_target(id);
    if (!target)
        return Result<void>::failure(*target.error());
    return send_signal(*target.value(), SIGTERM);
}

Result<void> ProcessControl::set_priority(ProcessId id, ProcessPriority priority)
{
    const auto nice = nice_value(priority);
    if (!nice && priority != ProcessPriority::realtime)
        return Result<void>::failure({ErrorCode::invalid_argument, "Invalid process priority."});
    const auto target = open_target(id);
    if (!target)
        return Result<void>::failure(*target.error());

    const auto pid = static_cast<pid_t>(id.pid);
    const int original = sched_getscheduler(pid);
    if (original < 0)
        return Result<void>::failure(control_error("Could not read the scheduling policy", errno));
    const auto policy = original & ~SCHED_RESET_ON_FORK;
    if (const auto live = still_running(*target.value()); !live)
        return live;

    if (priority == ProcessPriority::realtime) {
        if (policy == SCHED_RR || policy == SCHED_FIFO)
            return Result<void>::success();
        sched_param params{};
        params.sched_priority = sched_get_priority_min(SCHED_RR);
        if (params.sched_priority < 0 ||
            sched_setscheduler(pid, SCHED_RR | SCHED_RESET_ON_FORK, &params) != 0)
            return Result<void>::failure(control_error("Could not enable realtime scheduling", errno));
        return still_running(*target.value());
    }

    // Set nice first so a failed permission check does not discard the old policy.
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(id.pid), *nice) != 0)
        return Result<void>::failure(control_error("Could not change process priority", errno));
    if (policy == SCHED_RR || policy == SCHED_FIFO || policy == SCHED_DEADLINE) {
        if (const auto live = still_running(*target.value()); !live)
            return live;
        const sched_param params{};
        if (sched_setscheduler(pid, SCHED_OTHER | (original & SCHED_RESET_ON_FORK), &params) != 0)
            return Result<void>::failure(control_error("Nice changed, but the scheduling policy could not be reset", errno));
    }
    return still_running(*target.value());
}

Result<void> ProcessControl::launch_debugger(ProcessId id)
{
    const auto target = open_target(id);
    if (!target)
        return Result<void>::failure(*target.error());

    const auto pid = std::to_string(id.pid);
    constexpr struct { const char* program; const char* option; } terminals[] = {
        {"x-terminal-emulator", "-e"}, {"konsole", "-e"}, {"gnome-terminal", "--"},
        {"xfce4-terminal", "-x"}, {"xterm", "-e"}
    };
    // Resolve GDB before opening a terminal so a missing binary has a visible error.
    const char* path = SDL_getenv("PATH");
    std::string debugger;
    std::string_view directories = path ? path : "";
    while (!directories.empty()) {
        const auto separator = directories.find(':');
        const auto directory = directories.substr(0, separator);
        if (directory.starts_with('/')) {
            auto candidate = std::string(directory) + "/gdb";
            if (access(candidate.c_str(), X_OK) == 0) {
                debugger = std::move(candidate);
                break;
            }
        }
        if (separator == std::string_view::npos)
            break;
        directories.remove_prefix(separator + 1);
    }
    if (debugger.empty())
        return Result<void>::failure({ErrorCode::unsupported, "Install GDB and add it to PATH."});
    for (const auto& terminal : terminals) {
        if (const auto live = still_running(*target.value()); !live)
            return live;
        const char* args[] = {terminal.program, terminal.option, debugger.c_str(), "-nx", "-p", pid.c_str(), nullptr};
        if (auto* child = SDL_CreateProcess(args, false)) {
            SDL_DestroyProcess(child);
            return Result<void>::success();
        }
    }
    return Result<void>::failure({ErrorCode::unsupported, "Install a supported terminal to open GDB."});
}

namespace {

#ifdef OPENTASKMAN_EMBED_WINE_BRIDGE
extern "C" const unsigned char opentaskman_wine_payload_begin[];
extern "C" const unsigned char opentaskman_wine_payload_end[];
#endif

struct BridgeImage {
    int fd;
    explicit BridgeImage(int descriptor) noexcept : fd(descriptor) {}
    BridgeImage(BridgeImage&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~BridgeImage() { if (fd >= 0) close(fd); }

    [[nodiscard]] std::string path() const
    {
        return "/proc/" + std::to_string(getpid()) + "/fd/" + std::to_string(fd);
    }
};

Result<BridgeImage> open_bridge_image()
{
#ifdef OPENTASKMAN_EMBED_WINE_BRIDGE
    BridgeImage image(memfd_create("opentaskman-wine-channels.exe", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (image.fd < 0)
        return Result<BridgeImage>::failure(io_error("Could not create the Wine helper in memory", errno));

    const auto size = reinterpret_cast<std::uintptr_t>(opentaskman_wine_payload_end) -
                      reinterpret_cast<std::uintptr_t>(opentaskman_wine_payload_begin);
    std::span remaining(opentaskman_wine_payload_begin, size);
    while (!remaining.empty()) {
        const auto written = write(image.fd, remaining.data(), remaining.size());
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return Result<BridgeImage>::failure(io_error("Could not load the Wine helper into memory",
                                                         written == 0 ? EIO : errno));
        remaining = remaining.subspan(static_cast<std::size_t>(written));
    }
    if (fcntl(image.fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL) < 0)
        return Result<BridgeImage>::failure(io_error("Could not seal the Wine helper image", errno));
    return Result<BridgeImage>::success(std::move(image));
#else
    return Result<BridgeImage>::failure({ErrorCode::unsupported, "This build does not include the Wine channel helper."});
#endif
}

std::string proc_path(ProcessId id, std::string_view leaf)
{
    return "/proc/" + std::to_string(id.pid) + "/" + std::string(leaf);
}

bool is_wine_process(ProcessId id)
{
    const auto path = proc_path(id, "maps");
    const auto maps = read_file(AT_FDCWD, path.c_str());
    if (!maps)
        return false;
    std::string_view lines = *maps.value();
    while (!lines.empty()) {
        auto line = next_line(lines);
        if (line.ends_with("/ntdll.so") || line.ends_with("/ntdll.so (deleted)"))
            return true;
    }
    return false;
}

std::optional<std::string> wine_prefix(ProcessId id)
{
    const auto path = proc_path(id, "environ");
    const auto environment = read_file(AT_FDCWD, path.c_str());
    if (!environment)
        return std::nullopt;
    std::string_view env = *environment.value(), prefix, home;
    while (!env.empty()) {
        const auto end = env.find('\0');
        const auto entry = env.substr(0, end);
        if (entry.starts_with("WINEPREFIX="))
            prefix = entry.substr(11);
        else if (entry.starts_with("HOME="))
            home = entry.substr(5);
        env.remove_prefix(end == env.npos ? env.size() : end + 1);
    }
    if (!prefix.empty())
        return prefix.front() == '/' ? std::optional{std::string(prefix)} : std::nullopt;
    if (home.empty() || home.front() != '/')
        return std::nullopt;
    return std::string(home) + "/.wine";
}

struct BridgeChange { std::string_view name; DebugClass level; bool enabled; };

Result<std::vector<DebugChannel>> run_bridge(ProcessId id, std::optional<BridgeChange> change)
{
    using Reply = Result<std::vector<DebugChannel>>;
    const auto target = open_target(id);
    if (!target)
        return Reply::failure(*target.error());
    if (!is_wine_process(id))
        return Reply::failure({ErrorCode::unsupported, "The selected process is not a Wine process."});
    const auto prefix = wine_prefix(id);
    struct stat devices{};
    if (!prefix || stat((*prefix + "/dosdevices").c_str(), &devices) != 0 || !S_ISDIR(devices.st_mode))
        return Reply::failure({ErrorCode::permission_denied, "Could not read the selected Wine process's prefix."});

    using Environment = std::unique_ptr<SDL_Environment, decltype(&SDL_DestroyEnvironment)>;
    Environment env(SDL_CreateEnvironment(true), SDL_DestroyEnvironment);
    if (!env || !SDL_SetEnvironmentVariable(env.get(), "WINEPREFIX", prefix->c_str(), true) ||
        !SDL_SetEnvironmentVariable(env.get(), "WINEDEBUG", "-all", true))
        return Reply::failure({ErrorCode::system_failure, "Could not prepare the Wine helper environment."});

    const auto image = open_bridge_image();
    if (!image)
        return Reply::failure(*image.error());

    const auto executable = image.value()->path();
    const auto pid = std::to_string(id.pid);
    const auto name = change ? std::string(change->name) : std::string{};
    const auto level = change ? std::to_string(static_cast<unsigned>(change->level)) : std::string{};
    const char* args[] = {"wine", executable.c_str(), pid.c_str(),
                         change ? name.c_str() : nullptr, level.c_str(),
                         change && change->enabled ? "1" : "0", nullptr};
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (!props)
        return Reply::failure({ErrorCode::system_failure, SDL_GetError()});
    const bool configured = SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args) &&
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env.get()) &&
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP) &&
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP) &&
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    using Child = std::unique_ptr<SDL_Process, decltype(&SDL_DestroyProcess)>;
    Child child(configured ? SDL_CreateProcessWithProperties(props) : nullptr, SDL_DestroyProcess);
    SDL_DestroyProperties(props);
    if (!child)
        return Reply::failure({ErrorCode::temporarily_unavailable, std::string("Could not start the Wine helper. ") + SDL_GetError()});

    auto* out = SDL_GetProcessOutput(child.get());
    auto* in = SDL_GetProcessInput(child.get());
    std::string output;
    bool authorized = false, completed = false;
    if (out && in) {
        const auto deadline = SDL_GetTicks() + 4000;
        while (SDL_GetTicks() < deadline) {
            char buffer[2048];
            const auto count = SDL_ReadIO(out, buffer, sizeof(buffer));
            output.append(buffer, count);
            if (output.size() > 32768)
                break;
            if (!authorized && output.starts_with("OTM1 READY\r\n")) {
                if (const auto live = still_running(*target.value()); !live) {
                    SDL_KillProcess(child.get(), true);
                    return Reply::failure(*live.error());
                }
                if (SDL_WriteIO(in, "Y", 1) != 1 || !SDL_FlushIO(in))
                    break;
                authorized = true;
            }
            if (!count && SDL_GetIOStatus(out) == SDL_IO_STATUS_EOF) {
                completed = true;
                break;
            }
            if (!count)
                SDL_Delay(5);
        }
    }
    if (!completed) {
        SDL_KillProcess(child.get(), true);
        return Reply::failure({ErrorCode::temporarily_unavailable, "The Wine channel helper did not finish in time."});
    }
    if (const auto live = still_running(*target.value()); !live)
        return Reply::failure(*live.error());

    std::string_view reply = output;
    auto first = next_line(reply);
    if (first == "OTM1 READY\r")
        first = next_line(reply);
    if (first.starts_with("OTM1 ERR ")) {
        first.remove_prefix(9);
        const auto code = number<int>(word(first));
        if (code && *code >= 0 && *code <= static_cast<int>(ErrorCode::invalid_argument)) {
            if (first.starts_with(' ')) first.remove_prefix(1);
            if (first.ends_with('\r')) first.remove_suffix(1);
            return Reply::failure({static_cast<ErrorCode>(*code), std::string(first)});
        }
    }
    if (!authorized || first != "OTM1 OK\r")
        return Reply::failure({ErrorCode::system_failure, "The Wine channel helper returned an invalid response."});

    std::vector<DebugChannel> rows;
    while (!reply.empty()) {
        auto line = next_line(reply);
        const auto channel = word(line);
        const auto flags = number<unsigned>(word(line)), editable = number<unsigned>(word(line));
        if (channel.empty() || channel.size() > 14 || !flags || *flags > 255 || !editable || *editable > 1)
            return Reply::failure({ErrorCode::system_failure, "The Wine channel helper returned an invalid channel."});
        rows.push_back({std::string(channel), static_cast<unsigned char>(*flags), *editable == 1});
    }
    return Reply::success(std::move(rows));
}

} // namespace

bool ProcessControl::has_debug_channels()
{
#ifdef OPENTASKMAN_EMBED_WINE_BRIDGE
    return true;
#else
    return false;
#endif
}

bool ProcessControl::can_edit_debug_channels(ProcessId id)
{
    return id.generation && has_debug_channels() && is_wine_process(id);
}

Result<std::vector<DebugChannel>> ProcessControl::get_debug_channels(ProcessId id)
{
    return run_bridge(id, std::nullopt);
}

Result<DebugChannel> ProcessControl::set_debug_channel(ProcessId id, std::string_view name,
                                                      DebugClass level, bool enabled)
{
    auto result = run_bridge(id, BridgeChange{name, level, enabled});
    if (!result)
        return Result<DebugChannel>::failure(*result.error());
    auto& rows = *result.value();
    if (rows.size() != 1 || rows.front().name != name)
        return Result<DebugChannel>::failure({ErrorCode::system_failure, "The Wine channel helper returned the wrong channel."});
    return Result<DebugChannel>::success(std::move(rows.front()));
}

} // namespace opentaskman::platform
