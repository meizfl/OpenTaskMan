#include "process.h"
#include "applications.h"
#include "bsd_identity.hpp"

#include <SDL3/SDL.h>
#include <cstdio>
#include <unistd.h>

extern "C" {
void applications_read_x11(ApplicationList*);
bool application_action_x11(const Application*, bool);
bool application_state_x11(const Application*, ApplicationWindowState);
bool applications_arrange_x11(const Application*, size_t, WindowArrangement);
}

void applications_read(ApplicationList* list) { applications_read_x11(list); }
bool application_action(const Application* app, bool close) { return application_action_x11(app, close); }
bool application_set_window_state(const Application* app, ApplicationWindowState state)
{
    return application_state_x11(app, state);
}
bool applications_arrange(const Application* apps, size_t count, WindowArrangement layout)
{
    return applications_arrange_x11(apps, count, layout);
}

bool system_snapshot(Snapshot* snapshot)
{
    if (const auto memory = SDL_GetSystemRAM(); memory > 0)
        snapshot->memory_total = static_cast<uint64_t>(memory) * 1024 * 1024;
    FILE* ps = popen("LC_ALL=C /bin/ps -axww -o pid= -o ppid= -o uid= -o rss= -o comm=", "r");
    if (!ps) {
        std::snprintf(snapshot->error, sizeof(snapshot->error), "Cannot start BSD ps.");
        return false;
    }
    const auto uid = geteuid();
    char line[2048];
    bool complete = true;
    while (std::fgets(line, sizeof(line), ps)) {
        Process process{};
        unsigned owner{};
        unsigned long long rss{};
        if (std::sscanf(line, "%u %u %u %llu %1023[^\n]", &process.pid,
                        &process.parent_pid, &owner, &rss, process.name) != 5)
            continue;
        process.owned = owner == uid;
        process.started = opentaskman::platform::bsd_process_start(process.pid);
        process.has_identity = process.started != 0;
        process.rss = rss * 1024;
        process.has_rss = true;
        if (!snapshot_add(snapshot, process)) {
            complete = false;
            break;
        }
    }
    if (pclose(ps) != 0 || !complete) {
        std::snprintf(snapshot->error, sizeof(snapshot->error), "Cannot read the BSD process list.");
        return false;
    }
    return true;
}
