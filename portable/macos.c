#include "process.h"

#include <libproc.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/proc_info.h>
#include <sys/sysctl.h>
#include <unistd.h>

static bool read_identity(Process *process)
{
    struct proc_bsdinfo info;
    if (proc_pidinfo((int)process->pid, PROC_PIDTBSDINFO, 0, &info, (int)sizeof(info)) != (int)sizeof(info))
        return false;
    process->started = info.pbi_start_tvsec * UINT64_C(1000000) + info.pbi_start_tvusec;
    process->has_identity = true;
    process->parent_pid = info.pbi_ppid;
    process->owned = info.pbi_uid == geteuid();
    snprintf(process->name, sizeof(process->name), "%s",
             info.pbi_name[0] ? info.pbi_name : info.pbi_comm);
    return true;
}

static void read_totals(Snapshot *snapshot)
{
    mach_port_t host = mach_host_self();
    host_cpu_load_info_data_t cpu;
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(host, HOST_CPU_LOAD_INFO, (host_info_t)&cpu, &count) == KERN_SUCCESS) {
        for (int i = 0; i < CPU_STATE_MAX; ++i)
            snapshot->cpu_total += cpu.cpu_ticks[i];
        snapshot->cpu_idle = cpu.cpu_ticks[CPU_STATE_IDLE];
        snapshot->cpu_kernel_busy = cpu.cpu_ticks[CPU_STATE_SYSTEM];
        snapshot->has_cpu_kernel_busy = true;
    }

    uint64_t total;
    size_t size = sizeof(total);
    vm_size_t page_size;
    vm_statistics64_data_t vm;
    count = HOST_VM_INFO64_COUNT;
    if (sysctlbyname("hw.memsize", &total, &size, NULL, 0) == 0 &&
        host_page_size(host, &page_size) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &count) == KERN_SUCCESS) {
        uint64_t used_pages = (uint64_t)vm.active_count + vm.wire_count + vm.compressor_page_count;
        uint64_t used = used_pages * page_size;
        snapshot->memory_total = total;
        snapshot->memory_used = used < total ? used : total;
        snapshot->has_memory_used = true;
    }
    mach_port_deallocate(mach_task_self(), host);
}

bool system_snapshot(Snapshot *snapshot)
{
    int needed = proc_listpids(PROC_ALL_PIDS, 0, NULL, 0);
    if (needed <= 0 || needed > INT32_MAX / 2)
        return false;
    int capacity = needed * 2;
    pid_t *pids = malloc((size_t)capacity);
    if (!pids)
        return false;
    int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, capacity);
    bool ok = bytes > 0 && bytes < capacity;
    for (size_t i = 0; ok && i < (size_t)bytes / sizeof(*pids); ++i) {
        if (pids[i] <= 0)
            continue;
        Process process = {.pid = (uint32_t)pids[i]};
        if (!read_identity(&process) &&
            proc_name(pids[i], process.name, sizeof(process.name)) <= 0)
            snprintf(process.name, sizeof(process.name), "PID %u", process.pid);
        struct proc_taskinfo info;
        if (proc_pidinfo(pids[i], PROC_PIDTASKINFO, 0, &info, (int)sizeof(info)) == (int)sizeof(info)) {
            process.cpu_ns = info.pti_total_user + info.pti_total_system;
            process.rss = info.pti_resident_size;
            process.has_cpu = process.has_rss = true;
        }
        ok = snapshot_add(snapshot, process);
    }
    free(pids);
    read_totals(snapshot);
    return ok;
}
