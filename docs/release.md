# Release candidate checklist

## Build and verification

OpenTaskMan uses SDL3 and Cairo. See the [build instructions](../README.md) for Linux, Windows and macOS. Run CTest on each build and use the packaged files for a final launch check. Linux's Wine channel bridge is embedded when the MinGW cross-compiler is installed. The Linux archive contains one ELF executable and uses system libraries.

The build workflow covers Linux with GCC and Clang, Windows with MSYS2 UCRT64, and macOS with Apple Clang. It builds Release and runs CTest on every platform. Windows and macOS require live Networking and Users samples in the application smoke test. An empty session list is valid when the OS reports no sessions. The macOS jobs build and test arm64 and x86_64 slices, then combine them into one OpenTaskMan.app using lipo. Both native runners launch the same universal archive. The app links SDL3, Cairo, Pixman, libpng and zlib statically. Each native runner checks its slice of the universal executable for non-system imports and launches it through Cocoa with only system paths. Homebrew supplies build tools on the runner.

## Packaging

On a Linux host with `zip`, `unzip`, `sha256sum`, `readelf` and MinGW binutils:

```sh
scripts/package-release.sh \
  build-linux/taskmgr build-windows/taskmgr.exe \
  dist/windows-x86_64 dist
(cd dist && sha256sum -c SHA256SUMS)
```

Pass a Windows runtime directory containing the DLLs from the same toolchain as the Windows build and their `licenses/` directory. Packaging checks both executable architectures, the Windows import closure, and the binaries read back from both archives. It produces `taskmgr-linux-x86_64.zip`, `taskmgr-windows-x86_64.zip`, and `SHA256SUMS`. These checksums identify individual builds. Repeat builds can differ as compilers or dependencies change.

## Platform coverage

- **Linux** uses /proc for process and performance data, system interface APIs for networking, and the system login service or login records for sessions. The bundled x86-64 ELF requires the system SDL3, Cairo, XCB, Wayland and C++ runtime. A compatible Wine installation is needed for Wine channel editing.
- **Windows** uses Tool Help and PSAPI for processes, PDH and system APIs for CPU and memory, IP Helper for network counters and addresses, and WTS for sessions. Wine can expose fewer session details than native Windows.
- **macOS** uses libproc and Mach for processes and CPU, the system swap counters, and the interface and login-record APIs for networking and sessions. The macOS job covers build and tests once run on a macOS runner.
- **FreeBSD, OpenBSD and NetBSD** need separate, platform-verified providers before binaries can be offered for them.

Login sessions are read-only and reflect records visible to the current process. The Users tab distinguishes unavailable data from an empty list. The [English user guide](user-guide.md) is available in Help → Contents.

## Dependencies and provenance

The Windows archive includes SDL3, Cairo and their MSYS2 runtime dependencies. The accompanying license notices are in `windows-x86_64/licenses/`. System DLLs are supplied by Windows. The Windows icon matches `programs/taskmgr/taskmgr.ico` from Wine 11.23. The legacy sources and resources in the repository are outside the portable CMake target except for that icon. [Wine 11.23 Task Manager sources](https://github.com/wine-mirror/wine/tree/wine-11.23/programs/taskmgr) · [MSYS2 package index](https://packages.msys2.org/)

## Before a public release

- Obtain the project owner's decision on the portable project's license and review distribution terms and source availability for the bundled runtimes and Wine resource.
- Run the workflow and verify native Windows and macOS launches. A Wine run checks the Windows artifact within the Wine environment.
- Test real displays at multiple scale factors and review the keyboard workflow. The automated Cairo test covers a 2× renderer. The bundled guide and interface are English, and additional UI translations are pending.
- Record the OS versions and dependency versions used, attach the verified archives and checksums, and publish only after the remaining target-platform and release decisions.
