#!/usr/bin/env bash
# Build the portable macOS distribution's static archives in a separate prefix.
set -euo pipefail

if [[ $(uname -s) != Darwin || $# != 1 ]]; then
    echo "Usage on macOS: $0 DEPENDENCY_PREFIX" >&2
    exit 2
fi
mkdir -p -- "$1"
prefix=$(cd "$1" && pwd)
if [[ -n $(ls -A "$prefix") ]]; then
    echo "The dependency prefix must be empty." >&2
    exit 2
fi
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
cd "$stage"
jobs=$(sysctl -n hw.logicalcpu)
export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-13.0}
export PKG_CONFIG_PATH=
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:$prefix/share/pkgconfig"

fetch() {
    local url=$1 file=$2 digest=$3 mirror=${4:-}
    if ! curl -fLSs --connect-timeout 10 --max-time 120 --retry 2 "$url" -o "$file"; then
        [[ -n "$mirror" ]] || return 1
        curl -fLSs --connect-timeout 10 --max-time 120 --retry 2 "$mirror" -o "$file"
    fi
    printf '%s  %s\n' "$digest" "$file" | shasum -a 256 -c
    tar -xf "$file"
}

fetch https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz \
    SDL3-3.4.22.tar.gz 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
fetch https://deb.debian.org/debian/pool/main/c/cairo/cairo_1.18.6.orig.tar.xz \
    cairo-1.18.6.tar.xz 1c767308174337a74694da0f3ec069c271452163a1ef4540964c50c301f157d4 \
    https://cairographics.org/releases/cairo-1.18.6.tar.xz
fetch https://www.x.org/releases/individual/lib/pixman-0.46.4.tar.gz \
    pixman-0.46.4.tar.gz d09c44ebc3bd5bee7021c79f922fe8fb2fb57f7320f55e97ff9914d2346a591c \
    https://cairographics.org/releases/pixman-0.46.4.tar.gz
fetch https://codeload.github.com/pnggroup/libpng/tar.gz/refs/tags/v1.6.59 \
    libpng-1.6.59.tar.gz 2540302a1844ad2b2b501977abecfa850f265f97b78f065a712ab4074a89f5b5
fetch https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v1.3.2 \
    zlib-1.3.2.tar.gz b99a0b86c0ba9360ec7e78c4f1e43b1cbdf1e6936c8fa0f6835c0cd694a495a1

(
    cd zlib-1.3.2
    ./configure --static --prefix="$prefix"
    make -j "$jobs" install
)

cmake -S libpng-1.6.59 -B png-build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_FRAMEWORK=OFF -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
    -DZLIB_INCLUDE_DIR="$prefix/include" -DZLIB_LIBRARY="$prefix/lib/libz.a"
cmake --build png-build --parallel "$jobs"
cmake --install png-build

meson setup pixman-build pixman-0.46.4 --prefix "$prefix" --libdir lib \
    --buildtype release --default-library static -Dtests=disabled -Ddemos=disabled
meson compile -C pixman-build -j "$jobs"
meson install -C pixman-build

meson setup cairo-build cairo-1.18.6 --prefix "$prefix" --libdir lib \
    --buildtype release --default-library static --wrap-mode nodownload \
    -Dquartz=enabled -Dpng=enabled -Dzlib=enabled -Dfreetype=disabled -Dfontconfig=disabled \
    -Dxlib=disabled -Dxcb=disabled -Dglib=disabled -Dlzo=disabled -Dtests=disabled
meson compile -C cairo-build -j "$jobs"
meson install -C cairo-build

cmake -S SDL3-3.4.22 -B sdl-build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_FRAMEWORK=OFF -DSDL_TEST_LIBRARY=OFF \
    -DSDL_TESTS=OFF -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_HIDAPI_LIBUSB=OFF
cmake --build sdl-build --parallel "$jobs"
cmake --install sdl-build

notices="$prefix/licenses"
mkdir -p "$notices"/{SDL3,Cairo,Pixman,libpng,zlib}
cp SDL3-3.4.22/LICENSE.txt "$notices/SDL3/"
cp cairo-1.18.6/COPYING* "$notices/Cairo/"
cp pixman-0.46.4/COPYING "$notices/Pixman/"
cp libpng-1.6.59/LICENSE "$notices/libpng/"
cp zlib-1.3.2/LICENSE "$notices/zlib/"
