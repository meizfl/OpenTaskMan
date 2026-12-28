# OpenTaskMan User Guide

OpenTaskMan monitors applications, processes, CPU, memory, and network interfaces. Use the tabs to switch views. Press F5 or choose View > Refresh Now to sample immediately.

## Applications

Applications lists the windows exposed by your desktop session. Double-click a window or choose Switch To to bring it forward. End Task asks the application to close, giving it a chance to prompt you to save your work.

Use Ctrl+click to select several windows. The Windows menu and the right-click menu can tile the selection horizontally or vertically, cascade it, minimize it, or maximize it. Window tiling is available on Windows and with a compatible X11 window manager. Native Wayland windows may support basic actions without supporting tiling.

Use View to switch between Details, Small Icons, and Large Icons. Go To Process selects the process associated with an application window when its PID is available.

The arrow beside **Open** lists the last four successful commands. The history is stored in your OpenTaskMan preferences. Use the arrow keys to highlight a command and Enter to put it in the field.

## Processes

Type a name in the search field or press Ctrl+F to focus it. The table updates as you type.

The Processes tab shows image names, process IDs, CPU usage, accumulated CPU time, and resident memory. Click a heading to sort. Choose View > Select Columns to change which values appear. Show processes from all users includes other accounts where the operating system exposes their data.

Right-click a process to open its actions. End Process and End Process Tree ask for confirmation. The tree action uses the descendants available in the current snapshot. On Linux, End Process requests termination with SIGTERM. Save your work before ending an application.

Set Priority changes scheduling priority when your account has the required rights. Realtime asks for confirmation because it can make the desktop unresponsive. On Linux, realtime scheduling applies to the main thread. On BSD, available levels map to nice values. Affinity, realtime scheduling, and debugger launch are unavailable on BSD.

Set Affinity lets you choose logical CPUs. Select at least one CPU and click OK. On Linux, the mask applies to the main thread and is subject to the process's cpuset. On Windows, affinity editing is available for systems with a single processor group.

Debug opens a local debugger. The Linux build uses GDB in a supported terminal. The Windows build uses WinDbg or CDB from PATH, or WineDbg when running under Wine. Attaching can pause the selected process. The operating system controls access.

## Wine debug channels

Select a running Wine process in Processes, right-click it, and choose Edit Debug Channels. The dialog lists named channels already configured for that process. The trace, warn, fixme, and err boxes show which message classes are enabled. Click a writable box or use the arrow keys and Space. Changes take effect immediately. Refresh or F5 reads the flags again.

Wine decides which channels can change at runtime. Start the application with a dynamically configurable named channel if you need to change it later. For example, launching with WINEDEBUG=+relay registers relay with all its message classes enabled. Choose a narrower channel when relay output would be too noisy.

The Linux build uses Wine from PATH and launches its embedded channel helper from memory. It uses the selected process's Wine prefix and verifies the Linux and Windows process identities before editing. The bridge supports the Wine 9.0–9.22, 10.0–10.20, and 11.0–11.23 release series, plus 9.0.1 and 12.0-rc1 through rc3. It requires a compatible 64-bit Wine process. The Windows build uses its current Wine session and requires the target to have a compatible architecture.

If a channel is grey, Wine exposes it as read-only. If the list is empty, the process has no named channels configured. Restart that application with the channel you want in WINEDEBUG. The editor is unavailable for native applications.

## Services

Services lists active services visible to the operating system account running OpenTaskMan. Select the PID header to sort by process ID and select it again to reverse the order. Select Name to restore alphabetical order. A dash in the PID column means that the service manager did not report a process ID. Services such as completed systemd one-shot units can be active without a running process.

Windows reads the Service Control Manager. macOS reads visible launchd jobs. Linux queries systemd, OpenRC, or the SysV service utility. The available descriptions, groups, and process IDs depend on the service manager and account permissions. On OpenBSD the provider lists services with rcctl and runs the read-only rc.d checks available to the current user. On NetBSD it checks installed rc.d services when the account can read /etc/rc.conf. On FreeBSD and DragonFly BSD it checks enabled rc.d services. Select a service with the mouse or the arrow keys. Right-click a row or press Shift+F10 to copy its name or PID, or refresh the list. The Services view is read-only.

## Performance

The Performance tab shows CPU usage and memory usage over time. Green segments show the current reading and grey segments show the remaining scale. A dash means the reading is unavailable.

Choose View > CPU History to switch between one graph for all CPUs and a graph for each logical CPU. Per-CPU graphs wrap to fit the window. Scroll or use Page Up and Page Down to see additional rows. View > Show Kernel Times adds a kernel time trace when the platform reports it.

Memory displays choose binary units automatically, such as KiB, MiB, and GiB. Performance also shows swap or pagefile use, physical memory, commit charge, and kernel memory where the operating system provides them.

## Networking

Right-click an interface to bring it up or down. The operating system checks your permissions, and bringing it down asks for confirmation.

Networking lists interfaces, link state and speed, receive and transmit rates, and byte totals. A rate needs two samples. Interfaces with unavailable statistics show a dash.

## Users and sessions

The Users tab lists visible login sessions, their identifiers and account names. The state column is shown when the operating system reports it. The list depends on system login records or Windows Terminal Services permissions. Select a session with the mouse or arrow keys. Right-click a row to copy its account name or session ID, or refresh the table.

## Menus and keyboard shortcuts

Use File > New Task to launch a program or open a file, folder, or Internet address. Browse opens a file chooser. Options controls Always on Top, Minimize On Use, and Hide When Minimized where the desktop supports them.

View > Update Speed selects a sampling interval or pauses automatic updates. View > Theme selects System, Light, or Dark. Help > About OpenTaskMan shows information about the host system.

Ctrl+Tab switches tabs. F5 refreshes data. Shift+F10 opens the context menu for a selection. Escape closes an open menu or dialog. In this guide, use the mouse wheel, arrow keys, Page Up, Page Down, Home, or End to navigate.
