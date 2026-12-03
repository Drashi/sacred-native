#!/usr/bin/env bash
# Cross build for Linux x86_64 on a Linux ARM64 machine (Debian/Ubuntu): assembles an amd64 sysroot from the
# distribution's own packages, without root and without touching the system's package database. apt runs with a
# private state directory, downloads the amd64 packages and they are unpacked into build/x86_64-sysroot/root.
#   tools/build_x86_64_sysroot.sh       -> build/x86_64-sysroot/root (cmake/toolchain-x86_64-linux-gnu.cmake)
# Needs clang, lld, qemu-user (qemu-x86_64, for the tests) and binutils-x86-64-linux-gnu on the build machine.
# The binaries need the sysroot's glibc and libstdc++ at least, so the default is an old release: Ubuntu 22.04
# (jammy: glibc 2.35, the C++ headers of GCC 11), which the desktop distributions of the last years all exceed.
# Env: SACRED_X86_64_SYSROOT (default build/x86_64-sysroot/root; apt's files go beside it, in ../apt),
# SYSROOT_SUITE (default jammy), SYSROOT_MIRROR (default http://archive.ubuntu.com/ubuntu), SYSROOT_SECURITY
# (default http://security.ubuntu.com/ubuntu). Skipped when the sysroot exists; remove its directory to rebuild.
set -euo pipefail
cd "$(dirname "$0")/.."
[ "$(uname -s)" = Linux ] || { echo "build_x86_64_sysroot.sh: Linux only" >&2; exit 1; }
for tool in apt-get dpkg-deb clang ld.lld x86_64-linux-gnu-ar; do
    command -v "$tool" >/dev/null || { echo "build_x86_64_sysroot.sh: $tool is missing" >&2; exit 1; }
done
root="${SACRED_X86_64_SYSROOT:-build/x86_64-sysroot/root}"
mkdir -p "$root"
root=$(cd "$root" && pwd -P)
apt=$(dirname "$root")/apt
if [ -e "$root/usr/lib64/ld-linux-x86-64.so.2" ]; then echo "X86_64_SYSROOT_OK $root"; exit 0; fi
suite="${SYSROOT_SUITE:-jammy}"
mirror="${SYSROOT_MIRROR:-http://archive.ubuntu.com/ubuntu}"
security="${SYSROOT_SECURITY:-http://security.ubuntu.com/ubuntu}"
keyring=/usr/share/keyrings/ubuntu-archive-keyring.gpg
[ -s "$keyring" ] || { echo "build_x86_64_sysroot.sh: $keyring is missing (ubuntu-keyring)" >&2; exit 1; }
rm -rf "$apt" "$root"
mkdir -p "$apt"/etc/{apt.conf.d,preferences.d,sources.list.d,trusted.gpg.d} "$apt"/state/lists/partial \
    "$apt"/cache/archives/partial "$apt"/log "$root"
touch "$apt/state/status"
{
    echo "deb [arch=amd64 signed-by=$keyring] $mirror $suite main universe"
    echo "deb [arch=amd64 signed-by=$keyring] $mirror $suite-updates main universe"
    echo "deb [arch=amd64 signed-by=$keyring] $security $suite-security main universe"
} > "$apt/etc/sources.list"
opts=(-o "Dir::Etc=$apt/etc" -o "Dir::State=$apt/state" -o "Dir::State::status=$apt/state/status"
    -o "Dir::Cache=$apt/cache" -o "Dir::Log=$apt/log" -o APT::Architecture=amd64 -o APT::Architectures::=amd64
    -o Debug::NoLocking=1)
apt-get "${opts[@]}" update
gcc_major=$(apt-cache "${opts[@]}" depends gcc | sed -n 's/.*Depends: gcc-\([0-9]*\)$/\1/p' | head -n 1)
[ -n "$gcc_major" ] || { echo "build_x86_64_sysroot.sh: no gcc in $suite?" >&2; exit 1; }
# The C/C++ runtime to link against, what SDL2's back ends compile against (they load the libraries at run time) and
# Mesa (llvmpipe) for the GL tests under qemu-x86_64.
packages=(libc6-dev "libgcc-$gcc_major-dev" "libstdc++-$gcc_major-dev" linux-libc-dev zlib1g-dev
    libgl-dev libegl-dev libgles-dev libglx-dev libdrm-dev libgbm-dev
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxinerama-dev libxfixes-dev
    libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev
    libpulse-dev libasound2-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libibus-1.0-dev
    libgl1 libegl1 libgl1-mesa-dri libegl-mesa0 libglx-mesa0)
apt-get "${opts[@]}" install --download-only --no-install-recommends -y "${packages[@]}"
for deb in "$apt"/cache/archives/*.deb; do dpkg-deb -x "$deb" "$root"; done
# Merged /usr, as installed systems have it (older releases ship /lib, /lib64 in their packages): the loader and the
# libraries are found under both names.
for d in bin sbin lib lib64; do
    if [ -d "$root/$d" ] && [ ! -L "$root/$d" ]; then
        mkdir -p "$root/usr/$d"
        (cd "$root/$d" && tar -cf - .) | (cd "$root/usr/$d" && tar -xf -)
        rm -rf "${root:?}/$d"
    fi
    [ -e "$root/usr/$d" ] && [ ! -e "$root/$d" ] && ln -s "usr/$d" "$root/$d"
done
# Absolute links would point into the build machine's own /usr.
find "$root" -type l -lname '/*' | while read -r link; do
    ln -sfn "$root$(readlink "$link")" "$link"
done

[ -e "$root/usr/lib64/ld-linux-x86-64.so.2" ] || { echo "build_x86_64_sysroot.sh: no loader in $root" >&2; exit 1; }
echo "X86_64_SYSROOT_OK $root"
