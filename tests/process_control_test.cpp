#include "process_control.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <charconv>
#include <cstdlib>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <filesystem>
#else
#include "linux/provider.hpp"

#include <cerrno>
#include <chrono>
#include <linux/capability.h>
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#endif

using namespace opentaskman::core;
using opentaskman::platform::ProcessControl;

namespace {

#ifdef _WIN32

class ScopedUnprivilegedProcessAccess {
public:
    bool disable_debug_privilege()
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token_))
            return false;
        TOKEN_PRIVILEGES disabled{};
        disabled.PrivilegeCount = 1;
        if (!LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &disabled.Privileges[0].Luid))
            return false;
        DWORD previous_size{};
        if (!AdjustTokenPrivileges(token_, FALSE, &disabled, sizeof(previous_), &previous_, &previous_size))
            return false;
        const auto status = GetLastError();
        return status == ERROR_SUCCESS || status == ERROR_NOT_ALL_ASSIGNED;
    }

    ~ScopedUnprivilegedProcessAccess()
    {
        if (token_) {
            if (previous_.PrivilegeCount)
                AdjustTokenPrivileges(token_, FALSE, &previous_, 0, nullptr, nullptr);
            CloseHandle(token_);
        }
    }

private:
    HANDLE token_{};
    TOKEN_PRIVILEGES previous_{};
};

class Child {
public:
    explicit Child(bool deny_changes = false)
    {
        wchar_t executable[MAX_PATH]{};
        const auto length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
        REQUIRE(length > 0);
        REQUIRE(length < MAX_PATH);
        const auto path = std::filesystem::path(executable).parent_path() / L"opentaskman_control_child.exe";

        SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, FALSE};
        SECURITY_DESCRIPTOR descriptor{};
        alignas(DWORD) BYTE sid[SECURITY_MAX_SID_SIZE]{};
        alignas(DWORD) BYTE acl_buffer[256]{};
        if (deny_changes) {
            DWORD sid_size = sizeof(sid);
            REQUIRE(CreateWellKnownSid(WinWorldSid, nullptr, sid, &sid_size));
            REQUIRE(InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION));
            auto* acl = reinterpret_cast<ACL*>(acl_buffer);
            REQUIRE(InitializeAcl(acl, sizeof(acl_buffer), ACL_REVISION));
            REQUIRE(AddAccessDeniedAce(acl, ACL_REVISION, PROCESS_TERMINATE | PROCESS_SET_INFORMATION, sid));
            REQUIRE(AddAccessAllowedAce(acl, ACL_REVISION, PROCESS_ALL_ACCESS, sid));
            REQUIRE(SetSecurityDescriptorDacl(&descriptor, TRUE, acl, FALSE));
            attributes.lpSecurityDescriptor = &descriptor;
        }

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        REQUIRE(CreateProcessW(path.c_str(), nullptr, deny_changes ? &attributes : nullptr, nullptr,
                               FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process_));
        CloseHandle(process_.hThread);
    }

    ~Child()
    {
        if (WaitForSingleObject(process_.hProcess, 0) == WAIT_TIMEOUT) {
            // Cleanup uses the original fixture handle, even when the test deliberately restricted its ACL.
            TerminateProcess(process_.hProcess, 2);
            WaitForSingleObject(process_.hProcess, 2000);
        }
        CloseHandle(process_.hProcess);
    }

    ProcessId identity() const
    {
        FILETIME creation{}, exit{}, kernel{}, user{};
        REQUIRE(GetProcessTimes(process_.hProcess, &creation, &exit, &kernel, &user));
        return {process_.dwProcessId,
                (static_cast<std::uint64_t>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime};
    }

    auto priority() const { return GetPriorityClass(process_.hProcess); }
    bool running() const { return WaitForSingleObject(process_.hProcess, 0) == WAIT_TIMEOUT; }
    bool wait_for_exit() { return WaitForSingleObject(process_.hProcess, 3000) == WAIT_OBJECT_0; }

private:
    PROCESS_INFORMATION process_{};
};

constexpr auto low_priority = IDLE_PRIORITY_CLASS;

#else

class Child {
public:
    Child()
    {
        int ready[2];
        REQUIRE(pipe(ready) == 0);
        pid_ = fork();
        if (pid_ == 0) {
            close(ready[0]);
            const rlimit restriction{0, 0};
            const char initialized = '\1';
            if (setrlimit(RLIMIT_NICE, &restriction) != 0 || write(ready[1], &initialized, 1) != 1)
                _exit(2);
            close(ready[1]);
            for (;;)
                pause();
        }
        close(ready[1]);
        if (pid_ < 0) {
            close(ready[0]);
            FAIL("fork failed");
        }
        char initialized = 0;
        ssize_t count;
        do {
            count = read(ready[0], &initialized, 1);
        } while (count < 0 && errno == EINTR);
        close(ready[0]);
        if (count != 1 || initialized != '\1') {
            kill(pid_, SIGKILL);
            while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
            FAIL("child did not initialize");
        }
    }

    ~Child()
    {
        if (!reaped_) {
            // The fixture is our unreaped child, so its numeric PID cannot be recycled.
            kill(pid_, SIGKILL);
            int status;
            while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
        }
    }

    ProcessId identity() const
    {
        opentaskman::linux_backend::Provider provider;
        const auto result = provider.inspect_process({static_cast<std::uint64_t>(pid_)});
        REQUIRE(result);
        REQUIRE(result.value()->data.id.generation);
        return result.value()->data.id;
    }

    int priority() const
    {
        errno = 0;
        const int value = getpriority(PRIO_PROCESS, static_cast<id_t>(pid_));
        REQUIRE(errno == 0);
        return value;
    }

    bool running() const { return kill(pid_, 0) == 0; }

    bool wait_for_exit()
    {
        for (int i = 0; i < 300; ++i) {
            int status;
            const auto result = waitpid(pid_, &status, WNOHANG);
            if (result == pid_) {
                reaped_ = true;
                return WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM;
            }
            if (result < 0 && errno != EINTR)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        return false;
    }

private:
    pid_t pid_{};
    bool reaped_{};
};

constexpr auto low_priority = 19;

bool may_raise_nice_priority()
{
#if defined(SYS_capget)
    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3]{};
    if (syscall(SYS_capget, &header, data) == 0)
        return (data[CAP_TO_INDEX(CAP_SYS_NICE)].effective & CAP_TO_MASK(CAP_SYS_NICE)) != 0;
#endif
    return true;
}

#endif

void report_error(const Error* error)
{
    if (error)
        UNSCOPED_INFO(error->detail << ": " << error->native_error.message());
}

} // namespace

TEST_CASE("Process control rejects an unverified target before performing operations")
{
    Child child;
    ProcessControl control;
    const auto id = child.identity();
    const auto unverified = ProcessId{id.pid};
    const auto denied = control.terminate(unverified);
    REQUIRE(denied.error());
    CHECK(denied.error()->code == ErrorCode::invalid_argument);
    const auto rejected = control.set_priority(unverified, ProcessPriority::low);
    REQUIRE(rejected.error());
    CHECK(rejected.error()->code == ErrorCode::invalid_argument);
    CHECK(child.running());
}

TEST_CASE("Process control verifies identity, changes priority and terminates its fixture")
{
    Child child;
    ProcessControl controller;
    IProcessController& control = controller;
    ICapabilityProvider& capabilities = controller;
    const auto id = child.identity();
    const auto access = capabilities.get_process_capabilities(id);
    report_error(access.error());
    REQUIRE(access);
    CHECK(access.value()->get(Capability::terminate_process) == CapabilityStatus::available);
    CHECK(access.value()->get(Capability::set_process_priority) == CapabilityStatus::available);

    const auto before = child.priority();
    const ProcessId reused{id.pid, *id.generation + 1};
    const auto stale_access = capabilities.get_process_capabilities(reused);
    REQUIRE(stale_access.error());
    CHECK(stale_access.error()->code == ErrorCode::identity_mismatch);
    const auto stale_priority = control.set_priority(reused, ProcessPriority::low);
    REQUIRE(stale_priority.error());
    CHECK(stale_priority.error()->code == ErrorCode::identity_mismatch);
    CHECK(child.priority() == before);

    const auto stale_end = control.terminate(reused);
    REQUIRE(stale_end.error());
    CHECK(stale_end.error()->code == ErrorCode::identity_mismatch);
    CHECK(child.running());

    const auto changed = control.set_priority(id, ProcessPriority::low);
    report_error(changed.error());
    REQUIRE(changed);
    CHECK(child.priority() == low_priority);
    const auto observed = controller.get_priority(id);
    REQUIRE(observed);
    CHECK(*observed.value() == ProcessPriority::low);

    const auto ended = control.terminate(id);
    report_error(ended.error());
    REQUIRE(ended);
    REQUIRE(child.wait_for_exit());
    const auto gone = control.terminate(id);
    REQUIRE(gone.error());
    CHECK(gone.error()->code == ErrorCode::process_exited);
}

TEST_CASE("The kernel can deny changes even when the process identity is known")
{
    ProcessControl control;
#ifdef _WIN32
    ScopedUnprivilegedProcessAccess permissions;
    REQUIRE(permissions.disable_debug_privilege());
    Child child(true);
    const auto id = child.identity();
    const auto access = control.get_process_capabilities(id);
    report_error(access.error());
    REQUIRE(access);
    CHECK(access.value()->get(Capability::terminate_process) == CapabilityStatus::permission_denied);
    CHECK(access.value()->get(Capability::set_process_priority) == CapabilityStatus::permission_denied);
    const auto denied_end = control.terminate(id);
    REQUIRE(denied_end.error());
    CHECK(denied_end.error()->code == ErrorCode::permission_denied);
    const auto mask = control.get_affinity(id);
    REQUIRE(mask);
    const auto denied_affinity = control.set_affinity(id, mask.value()->selected);
    REQUIRE(denied_affinity.error());
    CHECK(denied_affinity.error()->code == ErrorCode::permission_denied);
    const auto denied_debug = control.launch_debugger(id);
    REQUIRE(denied_debug.error());
    CHECK(denied_debug.error()->code == ErrorCode::permission_denied);
    const auto denied_priority = control.set_priority(id, ProcessPriority::low);
#else
    if (may_raise_nice_priority())
        SKIP("Caller has CAP_SYS_NICE, so raising this fixture's priority would be allowed.");
    Child child;
    const auto id = child.identity();
    REQUIRE(control.set_priority(id, ProcessPriority::low));
    const auto denied_priority = control.set_priority(id, ProcessPriority::high);
    CHECK(child.priority() == low_priority);
#endif
    REQUIRE(denied_priority.error());
    CHECK(denied_priority.error()->code == ErrorCode::permission_denied);
    CHECK(child.running());
}
TEST_CASE("CPU affinity can narrow and restore a disposable process mask")
{
    Child child;
    ProcessControl control;
    const auto id = child.identity();
    const auto initial = control.get_affinity(id);
    report_error(initial.error());
    REQUIRE(initial);
    REQUIRE_FALSE(initial.value()->selected.empty());
    const unsigned cpu = initial.value()->selected.back();
    const auto narrowed = control.set_affinity(id, std::span(&cpu, 1));
    report_error(narrowed.error());
    REQUIRE(narrowed);
    const auto current = control.get_affinity(id);
    REQUIRE(current);
    CHECK(current.value()->selected == std::vector<unsigned>{cpu});

    const auto empty = control.set_affinity(id, {});
    REQUIRE(empty.error());
    CHECK(empty.error()->code == ErrorCode::invalid_argument);
    auto stale = id;
    ++*stale.generation;
    const auto rejected = control.set_affinity(stale, initial.value()->selected);
    REQUIRE(rejected.error());
    CHECK(rejected.error()->code == ErrorCode::identity_mismatch);
    const auto after_rejection = control.get_affinity(id);
    REQUIRE(after_rejection);
    CHECK(after_rejection.value()->selected == std::vector<unsigned>{cpu});

    REQUIRE(control.set_affinity(id, initial.value()->selected));
    const auto restored = control.get_affinity(id);
    REQUIRE(restored);
    CHECK(restored.value()->selected == initial.value()->selected);
}

TEST_CASE("Realtime respects native scheduling permissions and process identity")
{
    Child child;
    ProcessControl control;
    const auto id = child.identity();
    const auto before = control.get_priority(id);
    REQUIRE(before);
    auto stale = id;
    ++*stale.generation;
    const auto rejected = control.set_priority(stale, ProcessPriority::realtime);
    REQUIRE(rejected.error());
    CHECK(rejected.error()->code == ErrorCode::identity_mismatch);
    const auto result = control.set_priority(id, ProcessPriority::realtime);
    const auto observed = control.get_priority(id);
    REQUIRE(observed);
    if (!result) {
        REQUIRE(result.error());
        report_error(result.error());
        CHECK(result.error()->code == ErrorCode::permission_denied);
        CHECK(*observed.value() == *before.value());
    } else {
        CHECK(*observed.value() == ProcessPriority::realtime);
#ifdef _WIN32
        CHECK(child.priority() == REALTIME_PRIORITY_CLASS);
#else
        CHECK((sched_getscheduler(static_cast<pid_t>(id.pid)) & ~SCHED_RESET_ON_FORK) == SCHED_RR);
#endif
        REQUIRE(control.set_priority(id, ProcessPriority::normal));
        const auto restored = control.get_priority(id);
        REQUIRE(restored);
        CHECK(*restored.value() == ProcessPriority::normal);
    }
    CHECK(child.running());
}

TEST_CASE("Debugger launch rejects missing, stale and exited process identities")
{
    Child child;
    ProcessControl control;
    const auto id = child.identity();
    const auto unverified = control.launch_debugger({id.pid, {}});
    REQUIRE(unverified.error());
    CHECK(unverified.error()->code == ErrorCode::invalid_argument);
    auto stale = id;
    ++*stale.generation;
    const auto rejected = control.launch_debugger(stale);
    REQUIRE(rejected.error());
    CHECK(rejected.error()->code == ErrorCode::identity_mismatch);
    CHECK(child.running());
    REQUIRE(control.terminate(id));
    REQUIRE(child.wait_for_exit());
    const auto exited = control.launch_debugger(id);
    REQUIRE(exited.error());
    CHECK(exited.error()->code == ErrorCode::process_exited);
}

TEST_CASE("Wine debug channels read and change individual logging classes")
{
    using opentaskman::platform::DebugClass;
    Child child;
    ProcessControl control;
    auto id = child.identity();
#ifndef _WIN32
    if (const char* pid = std::getenv("TASKMGR_WINE_LINUX_PID")) {
        const std::string_view input = pid;
        const auto parsed = std::from_chars(input.data(), input.data() + input.size(), id.pid);
        REQUIRE(parsed.ec == std::errc{});
        REQUIRE(parsed.ptr == input.data() + input.size());
        const auto target = opentaskman::linux_backend::Provider{}.inspect_process({id.pid});
        REQUIRE(target);
        id = target.value()->data.id;
        REQUIRE(control.can_edit_debug_channels(id));
    }
#endif
    if (!control.can_edit_debug_channels(id)) {
        const auto unavailable = control.get_debug_channels(id);
        REQUIRE(unavailable.error());
        CHECK(unavailable.error()->code == ErrorCode::unsupported);
        const auto change = control.set_debug_channel(id, "otm_fixture", DebugClass::trace, false);
        REQUIRE(change.error());
        CHECK(change.error()->code == ErrorCode::unsupported);
        return;
    }
    const auto channels = control.get_debug_channels(id);
    report_error(channels.error());
    REQUIRE(channels);

#ifdef _WIN32
    if (!GetEnvironmentVariableW(L"TASKMGR_EXPECT_DEBUG_CHANNELS", nullptr, 0))
        return;
#endif
    const auto& rows = *channels.value();
    const auto fixture = std::ranges::find(rows, "otm_fixture", &opentaskman::platform::DebugChannel::name);
    REQUIRE(fixture != rows.end());
    REQUIRE(fixture->editable);
    for (const auto level : {DebugClass::trace, DebugClass::warn, DebugClass::fixme, DebugClass::err}) {
        const auto changed = control.set_debug_channel(id, fixture->name, level, !fixture->enabled(level));
        report_error(changed.error());
        REQUIRE(changed);
        CHECK(changed.value()->flags == (fixture->flags ^ static_cast<unsigned char>(level)));
        const auto restored = control.set_debug_channel(id, fixture->name, level, fixture->enabled(level));
        REQUIRE(restored);
        CHECK(restored.value()->flags == fixture->flags);
    }
    const auto fixed = std::ranges::find(rows, "otm_static", &opentaskman::platform::DebugChannel::name);
    REQUIRE(fixed != rows.end());
    CHECK_FALSE(fixed->editable);
    const auto denied = control.set_debug_channel(id, fixed->name, DebugClass::warn, false);
    REQUIRE(denied.error());
    CHECK(denied.error()->code == ErrorCode::unsupported);
    auto stale = id;
    ++*stale.generation;
    const auto invalid = control.set_debug_channel(stale, fixture->name, DebugClass::trace, false);
    REQUIRE(invalid.error());
    CHECK(invalid.error()->code == ErrorCode::identity_mismatch);
}
