#ifndef TASKMGR_PROCESS_H
#define TASKMGR_PROCESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t pid;
    uint32_t parent_pid;
    uint64_t started;
    uint64_t cpu_ns;
    uint64_t rss;
    bool has_identity;
    bool has_cpu;
    bool has_rss;
    bool owned;
    char name[1024];
    double cpu_percent;
} Process;

typedef struct {
    Process *items;
    size_t count;
    size_t capacity;
    uint64_t cpu_total;
    uint64_t cpu_idle;
    uint64_t cpu_kernel_busy;
    bool has_cpu_kernel_busy;
    uint64_t memory_total;
    uint64_t memory_used;
    bool has_memory_used;
    bool has_extended_memory;
    uint64_t handles;
    uint64_t threads;
    uint64_t cache;
    uint64_t commit[3];
    uint64_t kernel[3];
    char error[200];
} Snapshot;

/* Call with an empty snapshot. Release its storage even after a failure. */
bool system_snapshot(Snapshot *snapshot);
bool snapshot_add(Snapshot *snapshot, Process process);
void snapshot_free(Snapshot *snapshot);

#ifdef __cplusplus
}
#endif

#endif
