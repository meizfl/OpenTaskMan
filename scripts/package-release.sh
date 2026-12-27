#!/usr/bin/env bash
# Package verified x86-64 builds from a Linux build host.
set -euo pipefail

if (( $# != 4 )); then
    echo "Usage: $0 LINUX_ELF WINDOWS_EXE WINDOWS_RUNTIME_DIR OUTPUT_DIR" >&2
    exit 2
fi

linux_binary=$(realpath "$1")
windows_binary=$(realpath "$2")
runtime_dir=$(realpath "$3")
mkdir -p -- "$4"
output_dir=$(realpath "$4")
project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
inspect_pe=${OBJDUMP_PE:-x86_64-w64-mingw32-objdump}

readelf -h "$linux_binary" | awk '/Machine:/ && /X86-64/{found=1} END{exit !found}'
"$inspect_pe" -f "$windows_binary" | awk '/file format pei-x86-64/{found=1} END{exit !found}'
test -d "$runtime_dir/licenses"

stage=$(mktemp -d "$output_dir/.release-XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cd "$stage"
mkdir linux-x86_64 windows-x86_64
install -m 755 "$linux_binary" linux-x86_64/taskmgr
install -m 755 "$windows_binary" windows-x86_64/taskmgr.exe
cp -- "$runtime_dir"/*.dll windows-x86_64/
cp -R -- "$runtime_dir/licenses" windows-x86_64/licenses
install -m 644 "$project_dir/docs/windows-package.txt" windows-x86_64/README.txt

# System DLLs come from the target OS. Package every imported application DLL.
"$inspect_pe" -p windows-x86_64/taskmgr.exe windows-x86_64/*.dll |
    awk '/DLL Name:/{print tolower($3)}' | LC_ALL=C sort -u > imports.txt
find windows-x86_64 -maxdepth 1 -type f -iname '*.dll' -printf '%f\n' |
    tr '[:upper:]' '[:lower:]' | LC_ALL=C sort -u > bundled.txt
while IFS= read -r library; do
    case "$library" in
        api-ms-win-*.dll|ext-ms-win-*.dll|advapi32.dll|comctl32.dll|dwmapi.dll|dwrite.dll|gdi32.dll|imm32.dll|iphlpapi.dll|kernel32.dll|msimg32.dll|msvcrt.dll|ntdll.dll|ole32.dll|oleaut32.dll|pdh.dll|psapi.dll|rpcrt4.dll|secur32.dll|setupapi.dll|shell32.dll|ucrtbase.dll|user32.dll|usp10.dll|version.dll|winmm.dll|ws2_32.dll|wtsapi32.dll)
            continue ;;
    esac
    if ! grep -Fxq -- "$library" bundled.txt; then
        echo "Missing Windows runtime import $library" >&2
        exit 1
    fi
done < imports.txt

linux_zip=taskmgr-linux-x86_64.zip
windows_zip=taskmgr-windows-x86_64.zip
zip -q "$linux_zip" linux-x86_64/taskmgr
zip -qr "$windows_zip" windows-x86_64
unzip -tq "$linux_zip"
unzip -tq "$windows_zip"
unzip -p "$linux_zip" linux-x86_64/taskmgr | cmp - linux-x86_64/taskmgr
unzip -p "$windows_zip" windows-x86_64/taskmgr.exe | cmp - windows-x86_64/taskmgr.exe
sha256sum "$linux_zip" "$windows_zip" > SHA256SUMS
sha256sum -c SHA256SUMS
mv -f -- "$linux_zip" "$windows_zip" SHA256SUMS "$output_dir/"
