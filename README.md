# OpenTaskMan

OpenTaskMan is a cross-platform desktop task manager written in C++20 and C. SDL3 handles windows and input, and Cairo renders the interface. The classic layout is inspired by Wine Task Manager.

## Downloads

Get the latest binaries from [GitHub Releases](https://github.com/meizfl/OpenTaskMan/releases/latest).

| Platform | Download and run |
| --- | --- |
| Linux x86-64 | Download the ELF, run `chmod +x OpenTaskMan-linux-x86_64`, then launch it. It uses system SDL3, Cairo, XCB, Wayland and C++ runtime libraries. |
| Windows x86-64 | Extract the Windows ZIP and run `taskmgr.exe` inside it. Keep the included DLLs beside the executable. |
| macOS 13 or later | Extract the universal ZIP and open `OpenTaskMan.app` on Intel or Apple Silicon. SDL3 and Cairo are statically linked. Homebrew is unnecessary for running the app. |
| BSD | Build from source using the instructions below. FreeBSD, OpenBSD, NetBSD and DragonFly BSD are covered by the BSD test matrix. |

## Features

- **Applications** lists desktop windows and lets you switch to them or request a normal close. Linux supports Plasma Wayland and EWMH on X11. Other Wayland sessions may only expose XWayland windows. BSD uses X11. macOS lists AppKit applications and sends close requests to the application as a whole.
- **Processes** shows sortable process data. End Process asks for confirmation. Linux, macOS and BSD send `SIGTERM`. Windows uses `TerminateProcess`. Available controls depend on the platform and account permissions. On BSD, supported operations include termination and changing the nice value after checking the process start time. CPU usage is relative to one logical CPU and can exceed 100%.
- **Services** lists active services and shows their PID, description, status and group when available. It reads the Windows Service Control Manager, launchd on macOS, systemd, OpenRC and SysV on Linux, and rcctl or rc.d on BSD. On NetBSD the account needs read access to `/etc/rc.conf`.
- **Performance** shows CPU and memory history, per-CPU graphs, and swap or pagefile usage when the OS reports it. The [Performance guide](docs/performance.md) describes the available metrics.
- **Networking** shows interfaces, RX/TX rates, total traffic and IP addresses when the OS exposes them.
- **Users** shows login sessions visible to the current account.

Data is collected in the background. The default refresh interval is one second. Change it in **View** or press **F5** for a manual refresh. A dash indicates missing or pending data. **File → New Task** opens a program, file, folder or URL in a separate dialog.

**Help → Contents** opens the built-in [English user guide](docs/user-guide.md). On Linux, **Edit Debug Channels** requires Wine on `PATH`. CMake embeds the Wine helper in the Linux executable if `x86_64-w64-mingw32-g++` is available at build time.

## Build from source

The build requires CMake 3.20 or newer, C and C++20 compilers, SDL 3.2 or newer, and Cairo 1.18 or newer.

### Linux and BSD

Install development packages for SDL3, Cairo and XCB, plus pkg-config. On Linux, also install Wayland development files and `wayland-scanner`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/taskmgr
```

See the [BSD CI workflow](.github/workflows/bsd.yml) for package names and platform-specific build settings.

### macOS

Install the build dependencies with `brew install cmake sdl3 cairo pkgconf` for a development build. Run the same CMake commands and launch the bundle with `open build/taskmgr.app`.

To build the app with static dependencies, install CMake, Ninja, Meson and pkgconf. The script builds pinned versions of SDL3, Cairo, Pixman, libpng and zlib.

```sh
scripts/build-macos-static-deps.sh "$PWD/build-macos-deps"
cmake -S . -B build-macos -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  -DOPENTASKMAN_MACOS_STATIC_PREFIX="$PWD/build-macos-deps"
cmake --build build-macos
open build-macos/taskmgr.app
```

### Windows

For a Visual Studio build with vcpkg, set `VCPKG_ROOT` to your vcpkg installation and run PowerShell.

```powershell
& "$env:VCPKG_ROOT/vcpkg.exe" install sdl3:x64-windows cairo:x64-windows
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release
.\build\Release\taskmgr.exe
```

The [build workflow](.github/workflows/foundation.yml) also covers MSYS2 UCRT64.

## Tests and documentation

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

CMake uses an installed Catch2 3.8.1 or downloads that release and verifies its checksum. With Doxygen installed, `cmake --build build --target api_docs` generates API documentation.

On Linux, this smoke test collects process snapshots and renders the tabs without opening a visible window.

```sh
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software ./build/taskmgr --smoke-test
```

- [Architecture](docs/architecture.md) and [core contracts](docs/core-contracts.md)
- [Linux backend](docs/linux-backend.md) and [background data collection](docs/gui-foundation.md)
- [Process control](docs/process-control.md) and [release checklist](docs/release.md)
