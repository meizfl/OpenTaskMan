#import <AppKit/AppKit.h>
#include "applications.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

void applications_read(ApplicationList *list)
{
    @autoreleasepool {
        list->available = true;
        for (NSRunningApplication *running in NSWorkspace.sharedWorkspace.runningApplications) {
            pid_t pid = running.processIdentifier;
            const char *name = running.localizedName.UTF8String;
            if (running.activationPolicy != NSApplicationActivationPolicyRegular ||
                pid <= 0 || pid == getpid() || !name || !*name)
                continue;
            Application application = {
                .id = (uintptr_t)pid, .pid = (uint32_t)pid, .can_switch = true, .can_close = true
            };
            snprintf(application.title, sizeof(application.title), "%s", name);
            snprintf(application.key, sizeof(application.key), "%.6f",
                     running.launchDate.timeIntervalSince1970);
            if (!applications_add(list, &application))
                break;
        }
    }
}

bool application_action(const Application *application, bool close_window)
{
    @autoreleasepool {
        NSRunningApplication *running =
            [NSRunningApplication runningApplicationWithProcessIdentifier:(pid_t)application->pid];
        char key[64];
        snprintf(key, sizeof(key), "%.6f", running.launchDate.timeIntervalSince1970);
        if (!running || strcmp(key, application->key) != 0)
            return false;
        return close_window ? [running terminate] : [running activateWithOptions:0];
    }
}

bool application_set_window_state(const Application *application, ApplicationWindowState state)
{
    (void)application;
    (void)state;
    return false;
}

bool applications_arrange(const Application *items, size_t count, WindowArrangement layout)
{
    (void)items;
    (void)count;
    (void)layout;
    return false;
}
