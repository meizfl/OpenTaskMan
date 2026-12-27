#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include "process_control.hpp"

#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

namespace opentaskman::platform {
namespace {

using namespace core;

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle) noexcept : value(handle) {}
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    ~Handle() { if (value) CloseHandle(value); }
};

Error win_error(const char* operation, DWORD error)
{
    auto code = ErrorCode::system_failure;
    if (error == ERROR_ACCESS_DENIED || error == ERROR_PRIVILEGE_NOT_HELD)
        code = ErrorCode::permission_denied;
    else if (error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_FOUND)
        code = ErrorCode::process_exited;
    else if (error == ERROR_CALL_NOT_IMPLEMENTED || error == ERROR_NOT_SUPPORTED)
        code = ErrorCode::unsupported;
    return {code, operation, {static_cast<int>(error), std::system_category()}};
}

Result<Handle> open_target(ProcessId id, DWORD rights)
{
    if (!id.pid || id.pid > MAXDWORD || id.pid == GetCurrentProcessId() || !id.generation)
        return Result<Handle>::failure({ErrorCode::invalid_argument, "This process cannot be controlled here."});
    Handle target{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | rights, FALSE, static_cast<DWORD>(id.pid))};
    if (!target.value)
        return Result<Handle>::failure(win_error("Could not open the process", GetLastError()));
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(target.value, &creation, &exit, &kernel, &user))
        return Result<Handle>::failure(win_error("Could not verify the process", GetLastError()));
    const auto started = (static_cast<std::uint64_t>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
    if (!id.same_instance({id.pid, started}))
        return Result<Handle>::failure({ErrorCode::identity_mismatch, "The PID now belongs to a different process."});
    DWORD code;
    if (!GetExitCodeProcess(target.value, &code))
        return Result<Handle>::failure(win_error("Could not check process state", GetLastError()));
    if (code != STILL_ACTIVE)
        return Result<Handle>::failure({ErrorCode::process_exited, "The process has already exited."});
    return Result<Handle>::success(std::move(target));
}

std::optional<DWORD> priority_class(ProcessPriority priority)
{
    switch (priority) {
    case ProcessPriority::low: return IDLE_PRIORITY_CLASS;
    case ProcessPriority::below_normal: return BELOW_NORMAL_PRIORITY_CLASS;
    case ProcessPriority::normal: return NORMAL_PRIORITY_CLASS;
    case ProcessPriority::above_normal: return ABOVE_NORMAL_PRIORITY_CLASS;
    case ProcessPriority::high: return HIGH_PRIORITY_CLASS;
    case ProcessPriority::realtime: return REALTIME_PRIORITY_CLASS;
    }
    return std::nullopt;
}

} // namespace

Result<CapabilitySet> ProcessControl::get_system_capabilities()
{
    CapabilitySet result;
    result.set(Capability::terminate_process, CapabilityStatus::available);
    result.set(Capability::set_process_priority, CapabilityStatus::available);
    return Result<CapabilitySet>::success(result);
}

Result<CapabilitySet> ProcessControl::get_process_capabilities(ProcessId id)
{
    const auto identity = open_target(id, 0);
    if (!identity)
        return Result<CapabilitySet>::failure(*identity.error());
    CapabilitySet result;
    for (const auto& [feature, right] : {
        std::pair{Capability::terminate_process, DWORD{PROCESS_TERMINATE}},
        std::pair{Capability::set_process_priority, DWORD{PROCESS_SET_INFORMATION}}
    }) {
        const auto probe = open_target(id, right);
        if (probe) {
            result.set(feature, CapabilityStatus::available);
        } else {
            const auto error = probe.error()->code;
            if (error == ErrorCode::process_exited || error == ErrorCode::identity_mismatch)
                return Result<CapabilitySet>::failure(*probe.error());
            result.set(feature, error == ErrorCode::permission_denied ? CapabilityStatus::permission_denied :
                                error == ErrorCode::unsupported ? CapabilityStatus::unsupported :
                                CapabilityStatus::temporarily_unavailable);
        }
    }
    return Result<CapabilitySet>::success(result);
}

Result<std::optional<ProcessPriority>> ProcessControl::get_priority(ProcessId id)
{
    using PriorityResult = Result<std::optional<ProcessPriority>>;
    const auto target = open_target(id, 0);
    if (!target)
        return PriorityResult::failure(*target.error());
    switch (GetPriorityClass(target.value()->value)) {
    case 0: return PriorityResult::failure(win_error("Could not read process priority", GetLastError()));
    case IDLE_PRIORITY_CLASS: return PriorityResult::success(ProcessPriority::low);
    case BELOW_NORMAL_PRIORITY_CLASS: return PriorityResult::success(ProcessPriority::below_normal);
    case NORMAL_PRIORITY_CLASS: return PriorityResult::success(ProcessPriority::normal);
    case ABOVE_NORMAL_PRIORITY_CLASS: return PriorityResult::success(ProcessPriority::above_normal);
    case HIGH_PRIORITY_CLASS: return PriorityResult::success(ProcessPriority::high);
    case REALTIME_PRIORITY_CLASS: return PriorityResult::success(ProcessPriority::realtime);
    default: return PriorityResult::success(std::nullopt);
    }
}

Result<Affinity> ProcessControl::get_affinity(ProcessId id)
{
    const auto target = open_target(id, 0);
    if (!target)
        return Result<Affinity>::failure(*target.error());
    if (GetActiveProcessorGroupCount() != 1)
        return Result<Affinity>::failure({ErrorCode::unsupported, "CPU affinity is available for a single Windows processor group."});
    DWORD_PTR current{}, system{};
    if (!GetProcessAffinityMask(target.value()->value, &current, &system))
        return Result<Affinity>::failure(win_error("Could not read CPU affinity", GetLastError()));
    Affinity result;
    for (unsigned i = 0; i < sizeof(DWORD_PTR) * 8; ++i) {
        const auto bit = DWORD_PTR{1} << i;
        if (system & bit) result.available.push_back(i);
        if (current & bit) result.selected.push_back(i);
    }
    return Result<Affinity>::success(std::move(result));
}

Result<void> ProcessControl::set_affinity(ProcessId id, std::span<const unsigned> cpus)
{
    DWORD_PTR mask = 0;
    for (const auto cpu : cpus) {
        if (cpu >= sizeof(mask) * 8)
            return Result<void>::failure({ErrorCode::invalid_argument, "CPU index is outside the supported mask."});
        mask |= DWORD_PTR{1} << cpu;
    }
    if (!mask)
        return Result<void>::failure({ErrorCode::invalid_argument, "Select at least one CPU."});
    const auto target = open_target(id, PROCESS_SET_INFORMATION);
    if (!target)
        return Result<void>::failure(*target.error());
    if (GetActiveProcessorGroupCount() != 1)
        return Result<void>::failure({ErrorCode::unsupported, "CPU affinity is available for a single Windows processor group."});
    DWORD_PTR current{}, system{};
    if (!GetProcessAffinityMask(target.value()->value, &current, &system))
        return Result<void>::failure(win_error("Could not verify CPU availability", GetLastError()));
    if (mask & ~system)
        return Result<void>::failure({ErrorCode::invalid_argument, "A selected CPU is unavailable."});
    if (!SetProcessAffinityMask(target.value()->value, mask)) {
        const auto error = GetLastError();
        if (error == ERROR_INVALID_PARAMETER)
            return Result<void>::failure({ErrorCode::invalid_argument, "The selected CPU mask was rejected."});
        return Result<void>::failure(win_error("Could not set CPU affinity", error));
    }
    return Result<void>::success();
}

Result<void> ProcessControl::terminate(ProcessId id)
{
    const auto target = open_target(id, PROCESS_TERMINATE);
    if (!target)
        return Result<void>::failure(*target.error());
    if (!TerminateProcess(target.value()->value, 1))
        return Result<void>::failure(win_error("Could not end the process", GetLastError()));
    return Result<void>::success();
}

Result<void> ProcessControl::set_priority(ProcessId id, ProcessPriority priority)
{
    const auto value = priority_class(priority);
    if (!value)
        return Result<void>::failure({ErrorCode::invalid_argument, "Invalid process priority."});
    const auto target = open_target(id, PROCESS_SET_INFORMATION);
    if (!target)
        return Result<void>::failure(*target.error());
    const auto handle = target.value()->value;
    const auto previous = GetPriorityClass(handle);
    if (!previous)
        return Result<void>::failure(win_error("Could not read the previous priority", GetLastError()));
    if (previous == *value)
        return Result<void>::success();
    if (!SetPriorityClass(handle, *value))
        return Result<void>::failure(win_error("Could not change process priority", GetLastError()));
    if (priority == ProcessPriority::realtime) {
        const auto applied = GetPriorityClass(handle);
        if (!applied)
            return Result<void>::failure(win_error("Could not verify realtime priority", GetLastError()));
        if (applied != REALTIME_PRIORITY_CLASS) {
            if (applied != previous && !SetPriorityClass(handle, previous))
                return Result<void>::failure(win_error("Realtime was denied and the previous priority could not be restored",
                                                       GetLastError()));
            return Result<void>::failure({ErrorCode::permission_denied, "The system did not grant realtime priority."});
        }
    }
    return Result<void>::success();
}

namespace {
bool running_in_wine()
{
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
}

std::wstring wine_debugger_path()
{
    if (!running_in_wine())
        return {};
    std::array<wchar_t, MAX_PATH> system{};
    const auto size = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    if (!size || size >= system.size())
        return {};
    auto path = std::wstring(system.data(), size) + L"\\winedbg.exe";
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY) ? path : std::wstring{};
}

std::wstring find_debugger()
{
    const auto length = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (!length)
        return {};
    std::wstring paths(length, L'\0');
    const auto read = GetEnvironmentVariableW(L"PATH", paths.data(), length);
    if (!read || read >= length)
        return {};

    for (const auto* name : {L"WinDbgX.exe", L"windbg.exe", L"cdb.exe"}) {
        std::array<wchar_t, 32768> full{};
        const auto found = SearchPathW(paths.c_str(), name, nullptr, static_cast<DWORD>(full.size()),
                                       full.data(), nullptr);
        if (found && found < full.size())
            return std::wstring(full.data(), found);
    }
    return {};
}
} // namespace

bool ProcessControl::has_debug_channels()
{
    static const bool available = running_in_wine();
    return available;
}

bool ProcessControl::can_edit_debug_channels(ProcessId id)
{
    return has_debug_channels() && id.generation.has_value();
}

Result<void> ProcessControl::launch_debugger(ProcessId id)
{
    const auto target = open_target(id, PROCESS_ALL_ACCESS | SYNCHRONIZE);
    if (!target)
        return Result<void>::failure(*target.error());
    BOOL attached = FALSE;
    if (!CheckRemoteDebuggerPresent(target.value()->value, &attached))
        return Result<void>::failure(win_error("Could not check the debugger state", GetLastError()));
    if (attached)
        return Result<void>::failure({ErrorCode::invalid_argument, "A debugger is already attached."});

    auto debugger = wine_debugger_path();
    const bool wine = !debugger.empty();
    if (!wine)
        debugger = find_debugger();
    if (debugger.empty())
        return Result<void>::failure({ErrorCode::unsupported, "Install WinDbg or CDB and add it to PATH."});
    if (WaitForSingleObject(target.value()->value, 0) != WAIT_TIMEOUT)
        return Result<void>::failure({ErrorCode::process_exited, "The process is no longer available."});

    auto command = L"\"" + debugger + (wine ? L"\" " : L"\" -p ") + std::to_wstring(id.pid);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(debugger.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE,
                        nullptr, nullptr, &startup, &process))
        return Result<void>::failure(win_error("Could not start the debugger", GetLastError()));
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return Result<void>::success();
}

namespace {

// Wine's ntdll stores its per-process WINEDEBUG table after the PEB.
// Use the same layout as Wine Task Manager and require a complete, sorted table.
struct WineChannelRecord {
    unsigned char flags;
    char name[15];
};
static_assert(sizeof(WineChannelRecord) == 16);
constexpr unsigned char dynamic_channel = 0x80;

struct WineChannelTable {
    std::uintptr_t base;
    std::vector<DebugChannel> rows;
};

Result<WineChannelTable> read_wine_channels(HANDLE process)
{
    using TableResult = Result<WineChannelTable>;
    BOOL current_wow64{}, target_wow64{};
    if (!IsWow64Process(GetCurrentProcess(), &current_wow64) ||
        !IsWow64Process(process, &target_wow64))
        return TableResult::failure(win_error("Could not check the process architecture", GetLastError()));
    if (current_wow64 != target_wow64)
        return TableResult::failure({ErrorCode::unsupported, "The Wine process and OpenTaskMan must have the same architecture."});

    PROCESS_BASIC_INFORMATION info{};
    if (NtQueryInformationProcess(process, ProcessBasicInformation, &info, sizeof(info), nullptr) < 0 ||
        !info.PebBaseAddress)
        return TableResult::failure({ErrorCode::temporarily_unavailable, "Could not locate Wine's debug channel table."});
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const auto base = reinterpret_cast<std::uintptr_t>(info.PebBaseAddress) +
                      (sizeof(void*) == 8 ? 2 : 1) * system.dwPageSize;
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQueryEx(process, reinterpret_cast<const void*>(base), &memory, sizeof(memory)) ||
        memory.State != MEM_COMMIT || memory.Type != MEM_PRIVATE || memory.Protect != PAGE_READWRITE)
        return TableResult::failure({ErrorCode::unsupported, "This Wine process does not expose a compatible debug channel table."});

    const auto end = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
    if (end <= base)
        return TableResult::failure({ErrorCode::unsupported, "Invalid Wine debug channel table bounds."});
    const auto count = std::min<std::size_t>((end - base) / sizeof(WineChannelRecord),
                                             system.dwPageSize / sizeof(WineChannelRecord));
    std::vector<WineChannelRecord> data(count);
    if (!count || !ReadProcessMemory(process, reinterpret_cast<const void*>(base), data.data(),
                                      count * sizeof(WineChannelRecord), nullptr))
        return TableResult::failure(win_error("Could not read the debug channel table", GetLastError()));
    WineChannelTable table{base, {}};
    for (const auto& entry : data) {
        if (!entry.name[0])
            return TableResult::success(std::move(table));
        const auto* terminator = static_cast<const char*>(std::memchr(entry.name, 0, sizeof(entry.name)));
        if (!terminator)
            break;
        std::string name(entry.name, terminator);
        if (!std::ranges::all_of(name, [](unsigned char ch) {
                return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                       (ch >= '0' && ch <= '9') || ch == '_';
            }) || (!table.rows.empty() && table.rows.back().name >= name))
            break;
        table.rows.push_back({std::move(name), entry.flags, (entry.flags & dynamic_channel) != 0});
    }
    return TableResult::failure({ErrorCode::unsupported, "Wine's debug channel table has an unsupported layout."});
}

Error missing_wine()
{
    return {ErrorCode::unsupported, "Debug channels are available for processes in Wine."};
}
} // namespace

Result<std::vector<DebugChannel>> ProcessControl::get_debug_channels(ProcessId id)
{
    using Channels = Result<std::vector<DebugChannel>>;
    if (!running_in_wine())
        return Channels::failure(missing_wine());
    const auto target = open_target(id, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ);
    if (!target)
        return Channels::failure(*target.error());
    auto table = read_wine_channels(target.value()->value);
    if (!table)
        return Channels::failure(*table.error());
    return Channels::success(std::move(table.value()->rows));
}

Result<DebugChannel> ProcessControl::set_debug_channel(ProcessId id, std::string_view name,
                                                      DebugClass level, bool enabled)
{
    using Change = Result<DebugChannel>;
    if (!running_in_wine())
        return Change::failure(missing_wine());
    const auto bit = static_cast<unsigned char>(level);
    if (bit != 1 && bit != 2 && bit != 4 && bit != 8)
        return Change::failure({ErrorCode::invalid_argument, "Unknown debug class."});
    const auto target = open_target(id, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ |
                                        PROCESS_VM_WRITE | PROCESS_VM_OPERATION | SYNCHRONIZE);
    if (!target)
        return Change::failure(*target.error());
    const HANDLE handle = target.value()->value;
    auto table = read_wine_channels(handle);
    if (!table)
        return Change::failure(*table.error());
    const auto& rows = table.value()->rows;
    const auto row = std::ranges::find(rows, name, &DebugChannel::name);
    if (row == rows.end() || !row->editable)
        return Change::failure({ErrorCode::unsupported, "This Wine debug channel cannot be changed while the process runs."});
    auto* address = reinterpret_cast<void*>(table.value()->base +
                    static_cast<std::size_t>(row - rows.begin()) * sizeof(WineChannelRecord));
    // Re-read the exact record before changing just its logging flags.
    WineChannelRecord current{};
    if (!ReadProcessMemory(handle, address, &current, sizeof(current), nullptr))
        return Change::failure(win_error("Could not recheck the selected channel", GetLastError()));
    const auto* terminator = static_cast<const char*>(std::memchr(current.name, 0, sizeof(current.name)));
    if (!terminator || std::string_view(current.name, terminator) != name || !(current.flags & dynamic_channel))
        return Change::failure({ErrorCode::stale_data, "The Wine debug channel changed. Reopen the channel list."});
    if (WaitForSingleObject(handle, 0) != WAIT_TIMEOUT)
        return Change::failure({ErrorCode::process_exited, "The selected process has already exited."});
    const auto updated = static_cast<unsigned char>(enabled ? current.flags | bit : current.flags & ~bit);
    if (updated != current.flags && !WriteProcessMemory(handle, address, &updated, sizeof(updated), nullptr))
        return Change::failure(win_error("Could not change the selected channel", GetLastError()));
    unsigned char observed{};
    if (!ReadProcessMemory(handle, address, &observed, sizeof(observed), nullptr))
        return Change::failure(win_error("Could not verify the selected channel", GetLastError()));
    if ((observed & bit) != (updated & bit))
        return Change::failure({ErrorCode::stale_data, "Wine changed the selected channel before it could be verified."});
    return Change::success({std::string(name), observed, (observed & dynamic_channel) != 0});
}

} // namespace opentaskman::platform
