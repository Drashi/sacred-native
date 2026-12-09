#!/usr/bin/env bash
# Builds the pinned, minimal, LGPL-only FFmpeg that the movie adapter links dynamically (docs/notes/movie-playback.md).
# Output: build/ffmpeg/prefix (shared libraries + headers + pkg-config files). Only the ASF demuxer, the WMV/WMA
# decoders, swscale and swresample are enabled; no GPL code, no external libraries (--disable-autodetect), no network.
# Used on both Linux and macOS: distribution FFmpeg packages (Ubuntu's, Homebrew's) are GPL-configured and drag in
# unrelated libraries. On macOS the libraries are identified as @rpath/<name> (dev builds and the bundle set the rpath).
# FFmpeg compiles its configure line into the libraries (avutil_configuration), so it is configured for the neutral
# prefix /ffmpeg and installed through DESTDIR: no path of the build machine ends up in a shipped library.
# SACRED_TARGET_ARCH=x86_64 on a Linux ARM64 machine cross-builds into build/ffmpeg-x86_64/prefix with clang and the
# sysroot of tools/build_x86_64_sysroot.sh (cmake/toolchain-x86_64-linux-gnu.cmake). Without nasm the x86 assembly
# is left out (the C decoders remain; the game's movies are small). SACRED_FFMPEG_DIR=DIR builds into DIR/prefix
# instead (the PortMaster package, tools/dist/portmaster/make_package.sh).
set -euo pipefail
cd "$(dirname "$0")/.."
# macOS: the deployment target of the runtime and of tools/build_macos_deps.sh. Without it the libraries require the
# build machine's own macOS version and the bundle does not start on an older one.
[ "$(uname -s)" != Darwin ] || export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-15.0}"
version=8.0.1
sha256=05ee0b03119b45c0bdb4df654b96802e909e0a752f72e4fe3794f487229e5a41
arch="${SACRED_TARGET_ARCH:-$(uname -m)}" suffix='' cross=()
if [ "$arch" != "$(uname -m)" ]; then
    [ "$(uname -s)" = Linux ] && [ "$arch" = x86_64 ] ||
        { echo "build_ffmpeg.sh: cross builds target Linux x86_64 only" >&2; exit 1; }
    suffix=-$arch
    sysroot=$(cd "${SACRED_X86_64_SYSROOT:-build/x86_64-sysroot/root}" && pwd -P)
    # FFmpeg keeps its configure line in the library: the sysroot (a path of this machine) goes into a wrapper.
    mkdir -p "build/ffmpeg$suffix/bin"
    for c in clang clang++; do
        printf '#!/bin/sh\nexec %s --target=x86_64-linux-gnu --sysroot=%s -fuse-ld=lld "$@"\n' "$c" "$sysroot" \
            > "build/ffmpeg$suffix/bin/x86_64-linux-gnu-$c"
        chmod 755 "build/ffmpeg$suffix/bin/x86_64-linux-gnu-$c"
    done
    PATH=$PWD/build/ffmpeg$suffix/bin:$PATH
    cross=(--enable-cross-compile --arch=x86_64 --target-os=linux --cross-prefix=x86_64-linux-gnu-
        --cc=x86_64-linux-gnu-clang --cxx=x86_64-linux-gnu-clang++ --ld=x86_64-linux-gnu-clang)
fi
case "$arch" in x86_64 | i?86) command -v nasm >/dev/null || cross+=(--disable-x86asm) ;; esac
mkdir -p "${SACRED_FFMPEG_DIR:-build/ffmpeg$suffix}"
root=$(cd "${SACRED_FFMPEG_DIR:-build/ffmpeg$suffix}" && pwd)
dl=$root/dl src=$root/src build=$root/build prefix=$root/prefix
mkdir -p "$dl"
tarball=$dl/ffmpeg-$version.tar.xz
[ -s "$tarball" ] || curl -fsSL -o "$tarball" "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz"
if command -v sha256sum >/dev/null; then printf '%s  %s\n' "$sha256" "$tarball" | sha256sum --check -
else printf '%s  %s\n' "$sha256" "$tarball" | shasum -a 256 --check -; fi
rm -rf "$src" "$build"; mkdir -p "$src" "$build"
tar -C "$src" --strip-components=1 -xf "$tarball"
cd "$build"
# Configured through a relative path, so source file names (__FILE__) are relative too.
"../${src##*/}/configure" --prefix=/ffmpeg --enable-shared --disable-static --enable-pic \
    --disable-programs --disable-doc --disable-avdevice --disable-avfilter --disable-network --disable-autodetect \
    --disable-everything --enable-protocol=file --enable-demuxer=asf \
    --enable-decoder=wmv1,wmv2,wmv3,wmav1,wmav2,wmapro --enable-swscale --enable-swresample \
    --extra-version=sacred-native-minimal ${cross[@]+"${cross[@]}"}
make -j"${JOBS:-$(getconf _NPROCESSORS_ONLN)}"
rm -rf "$root/stage" "$prefix"
make install DESTDIR="$root/stage"
mkdir -p "$(dirname "$prefix")" && mv "$root/stage/ffmpeg" "$prefix" && rm -rf "$root/stage"
# The .pc files name the configured prefix; point them at the real one for this build.
sed -i.orig "s|=/ffmpeg|=$prefix|" "$prefix"/lib/pkgconfig/*.pc && rm -f "$prefix"/lib/pkgconfig/*.pc.orig
grep -q '^#define FFMPEG_LICENSE "LGPL' "$build/config.h" || { echo 'FFmpeg build is not LGPL' >&2; exit 1; }
if [ "$(uname -s)" = Darwin ]; then
    for lib in "$prefix"/lib/*.dylib; do
        [ -L "$lib" ] && continue
        id=$(otool -D "$lib" | sed -n 2p)
        install_name_tool -id "@rpath/${id##*/}" "$lib"
        otool -L "$lib" | awk 'NR>1 {print $1}' | while read -r dep; do
            case "$dep" in
                /ffmpeg/lib/* | "$prefix"/lib/*) install_name_tool -change "$dep" "@rpath/${dep##*/}" "$lib" ;;
            esac
        done

        codesign --force --sign - "$lib"
    done
fi

echo "FFMPEG_MINIMAL_OK $prefix"
