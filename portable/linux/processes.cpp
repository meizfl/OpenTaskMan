#include "provider.hpp"
#include "reading.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <pwd.h>
#include <unistd.h>

namespace opentaskman::linux_backend {
using namespace core;

Provider::Provider(std::string proc_root, std::string sys_root)
    : proc_root_(std::move(proc_root)), sys_root_(std::move(sys_root)),
      ticks_(sysconf(_SC_CLK_TCK)), page_size_(sysconf(_SC_PAGESIZE))
{
}

std::optional<std::chrono::nanoseconds> tick_duration(std::uint64_t ticks, long frequency)
{
    if (frequency <= 0)
        return std::nullopt;
    const long double ns = static_cast<long double>(ticks) * 1'000'000'000 / frequency;
    if (ns >= static_cast<long double>(std::numeric_limits<std::int64_t>::max()))
        return std::nullopt;
    return std::chrono::nanoseconds{static_cast<std::int64_t>(ns)};
}

static std::optional<ProcessState> process_state(std::string_view token)
{
    if (token == "R") return ProcessState::running;
    if (token == "S" || token == "I") return ProcessState::sleeping;
    if (token == "D") return ProcessState::blocked;
    if (token == "T" || token == "t") return ProcessState::stopped;
    if (token == "Z") return ProcessState::zombie;
    return std::nullopt;
}

static Result<ProcessInfo> read_process(int root, ProcessId target, long ticks, long page_size,
                                        bool details)
{
    const auto pid = std::to_string(target.pid);
    const int fd = openat(root, pid.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return Result<ProcessInfo>::failure(io_error(pid, errno, true));
    struct Directory { int fd; ~Directory() { close(fd); } } directory{fd};
    const auto stat = read_file(directory.fd, "stat");
    if (!stat)
        return Result<ProcessInfo>::failure(io_error(pid + "/stat", stat.error()->native_error.value(), true));

    const std::string_view line = *stat.value();
    const auto start = line.find('(');
    const auto end = line.rfind(')');
    if (end == line.npos || start >= end || start == 0 || line[start - 1] != ' ' ||
        number(line.substr(0, start - 1)) != target.pid)
        return Result<ProcessInfo>::failure({ErrorCode::system_failure, "Malformed process stat"});
    auto tail = line.substr(end + 1);
    std::array<std::string_view, 22> fields{};
    for (auto& field : fields)
        field = word(tail);
    const auto generation = number(fields[19]);
    if (!generation)
        return Result<ProcessInfo>::failure({ErrorCode::system_failure, "Missing process generation"});

    ProcessInfo process{{target.pid, generation}, utf8(line.substr(start + 1, end - start - 1))};
    if (target.generation && !target.same_instance(process.id))
        return Result<ProcessInfo>::failure({ErrorCode::identity_mismatch, "PID was reused"});
    process.state = process_state(fields[0]);
    process.parent_pid = number(fields[1]);
    const auto user = number(fields[11]);
    const auto kernel = number(fields[12]);
    if (user && kernel && *user <= UINT64_MAX - *kernel)
        process.cpu_time = tick_duration(*user + *kernel, ticks);
    process.thread_count = number<std::uint32_t>(fields[17]);
    process.virtual_memory_bytes = number(fields[20]);
    const auto pages = number(fields[21]);
    if (pages && page_size > 0 && *pages <= UINT64_MAX / static_cast<unsigned long>(page_size))
        process.resident_memory_bytes = *pages * static_cast<unsigned long>(page_size);

    const auto status = read_file(directory.fd, "status");
    if (status) {
        std::string_view remaining = *status.value();
        while (!remaining.empty()) {
            auto record = next_line(remaining);
            if (word(record) != "Uid:")
                continue;
            word(record);
            if (const auto uid = number<uid_t>(word(record))) {
                process.owned_by_current_user = *uid == geteuid();
                if (details) {
                    passwd entry{}, *account = nullptr;
                    char buffer[16384];
                    if (getpwuid_r(*uid, &entry, buffer, sizeof(buffer), &account) == 0 && account)
                        process.username = utf8(account->pw_name);
                }
            }
            break;
        }
    }

    if (details) {
        char path[4096];
        const auto length = readlinkat(directory.fd, "exe", path, sizeof(path));
        if (length > 0 && static_cast<std::size_t>(length) < sizeof(path))
            process.executable_path = utf8({path, static_cast<std::size_t>(length)});
        auto command = read_file(directory.fd, "cmdline");
        if (command) {
            auto& bytes = *command.value();
            if (!bytes.empty() && bytes.back() == '\0')
                bytes.pop_back();
            std::replace(bytes.begin(), bytes.end(), '\0', ' ');
            process.command_line = utf8(bytes);
        }
    }
    return Result<ProcessInfo>::success(std::move(process));
}

Reading<std::vector<ProcessInfo>> Provider::list_processes()
{
    struct CloseDirectory { void operator()(DIR* directory) const { closedir(directory); } };
    std::unique_ptr<DIR, CloseDirectory> directory(opendir(proc_root_.c_str()));
    if (!directory)
        return Reading<std::vector<ProcessInfo>>::failure(io_error(proc_root_, errno));
    std::vector<ProcessInfo> processes;
    for (;;) {
        errno = 0;
        auto* entry = readdir(directory.get());
        if (!entry) {
            if (errno)
                return Reading<std::vector<ProcessInfo>>::failure(io_error(proc_root_, errno));
            break;
        }
        const auto pid = number(entry->d_name);
        if (!pid || *pid == 0 || *pid > INT_MAX)
            continue;
        auto process = read_process(dirfd(directory.get()), {*pid}, ticks_, page_size_, false);
        if (process)
            processes.push_back(std::move(*process.value()));
    }
    return measured(std::move(processes));
}

Reading<ProcessInfo> Provider::get_process(ProcessId id)
{
    return read_one(id, true);
}

Reading<ProcessInfo> Provider::inspect_process(ProcessId id)
{
    return read_one(id, false);
}

Reading<ProcessInfo> Provider::read_one(ProcessId id, bool details)
{
    if (id.pid == 0 || id.pid > INT_MAX)
        return Reading<ProcessInfo>::failure({ErrorCode::invalid_argument, "Invalid Linux PID"});
    const int root = open(proc_root_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root < 0)
        return Reading<ProcessInfo>::failure(io_error(proc_root_, errno));
    struct Root { int fd; ~Root() { close(fd); } } directory{root};
    auto process = read_process(directory.fd, id, ticks_, page_size_, details);
    if (!process)
        return Reading<ProcessInfo>::failure(*process.error());
    return measured(std::move(*process.value()));
}

} // namespace opentaskman::linux_backend
