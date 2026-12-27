#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include "process.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <stdio.h>

static uint64_t filetime_value(FILETIME time)
{
    return ((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

typedef union {
    TOKEN_USER user;
    BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
} UserToken;

static bool query_user(HANDLE process, UserToken *user)
{
    HANDLE token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return false;
    DWORD size;
    bool ok = GetTokenInformation(token, TokenUser, user, sizeof(*user), &size) != 0;
    CloseHandle(token);
    return ok;
}

static void read_process(Process *process, PSID current_user)
{
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process->pid);
    if (!handle)
        return;
    UserToken owner;
    process->owned = current_user && query_user(handle, &owner) &&
                     EqualSid(current_user, owner.user.User.Sid);
    FILETIME creation, exit_time, kernel, user;
    if (GetProcessTimes(handle, &creation, &exit_time, &kernel, &user)) {
        process->started = filetime_value(creation);
        process->cpu_ns = (filetime_value(kernel) + filetime_value(user)) * 100;
        process->has_identity = process->has_cpu = true;
    }
    PROCESS_MEMORY_COUNTERS memory;
    if (GetProcessMemoryInfo(handle, &memory, sizeof(memory))) {
        process->rss = memory.WorkingSetSize;
        process->has_rss = true;
    }
    CloseHandle(handle);
}

bool system_snapshot(Snapshot *snapshot)
{
    HANDLE handle = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry = {.dwSize = sizeof(entry)};
    if (!Process32FirstW(handle, &entry)) {
        CloseHandle(handle);
        return false;
    }
    UserToken user_token;
    PSID user_sid = query_user(GetCurrentProcess(), &user_token) ? user_token.user.User.Sid : NULL;
    bool ok = true;
    do {
        Process process = {.pid = entry.th32ProcessID, .parent_pid = entry.th32ParentProcessID};
        if (!WideCharToMultiByte(CP_UTF8, 0, entry.szExeFile, -1, process.name,
                                 sizeof(process.name), NULL, NULL))
            snprintf(process.name, sizeof(process.name), "PID %u", process.pid);
        read_process(&process, user_sid);
        ok = snapshot_add(snapshot, process);
    } while (ok && Process32NextW(handle, &entry));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    CloseHandle(handle);

    FILETIME idle, kernel, user;
    if (GetSystemTimes(&idle, &kernel, &user)) {
        snapshot->cpu_idle = filetime_value(idle);
        const uint64_t kernel_time = filetime_value(kernel);
        snapshot->cpu_total = kernel_time + filetime_value(user);
        if (kernel_time >= snapshot->cpu_idle) {
            snapshot->cpu_kernel_busy = kernel_time - snapshot->cpu_idle;
            snapshot->has_cpu_kernel_busy = true;
        }
    }
    MEMORYSTATUSEX memory = {.dwLength = sizeof(memory)};
    if (GlobalMemoryStatusEx(&memory)) {
        snapshot->memory_total = memory.ullTotalPhys;
        snapshot->memory_used = memory.ullTotalPhys - memory.ullAvailPhys;
        snapshot->has_memory_used = true;
    }
    PERFORMANCE_INFORMATION performance;
    if (GetPerformanceInfo(&performance, sizeof(performance))) {
        uint64_t page_size = performance.PageSize;
        snapshot->has_extended_memory = true;
        snapshot->handles = performance.HandleCount;
        snapshot->threads = performance.ThreadCount;
        snapshot->cache = performance.SystemCache * page_size;
        snapshot->commit[0] = performance.CommitTotal * page_size;
        snapshot->commit[1] = performance.CommitLimit * page_size;
        snapshot->commit[2] = performance.CommitPeak * page_size;
        snapshot->kernel[0] = performance.KernelTotal * page_size;
        snapshot->kernel[1] = performance.KernelPaged * page_size;
        snapshot->kernel[2] = performance.KernelNonpaged * page_size;
    }
    return ok;
}
