#!/usr/bin/env bash
# Verify one slice and launch the app on its matching native runner.
set -euo pipefail

if [[ $# != 2 || $(uname -s) != Darwin ]]; then
    echo "Usage on macOS: $0 PATH_TO_APP ARCHITECTURE" >&2
    exit 2
fi
app=$1
architecture=$2
test "$(uname -m)" = "$architecture"

binary="$app/Contents/MacOS/taskmgr"
lipo "$binary" -verify_arch "$architecture"
codesign --verify --strict "$app"
otool -arch "$architecture" -L "$binary" |
    awk 'NR > 1 { print } NR > 1 && $1 !~ "^(/usr/lib/|/System/Library/)" {
        print "Unexpected runtime dependency:", $1; bad=1
    } END { exit bad }'

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
nm -arch "$architecture" -gU "$binary" > "$stage/symbols"
grep -Eq ' [Tt] _SDL_Init$' "$stage/symbols"
grep -Eq ' [Tt] _cairo_create$' "$stage/symbols"
env -i HOME="$HOME" PATH=/usr/bin:/bin TMPDIR="$stage" \
    SDL_VIDEODRIVER=cocoa SDL_RENDER_DRIVER=software \
    TASKMGR_EXPECT_NETWORK=1 TASKMGR_EXPECT_SESSIONS=1 TASKMGR_EXPECT_SERVICES=1 \
    TASKMGR_SCREENSHOT_PREFIX="$stage/view" \
    /usr/bin/arch "-$architecture" "$binary" --smoke-test
test -s "$stage/view-3.png"
test -s "$stage/view-4.png"
echo "Verified native Cocoa launch on $architecture"
