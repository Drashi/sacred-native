#!/usr/bin/env bash
# Builds the PortMaster package for Linux ARM64 handhelds: dist/sacred-native-portmaster-aarch64.zip, to unpack into
# the device's ports/ folder (tools/dist/portmaster/README.md).
#   tools/dist/portmaster/make_package.sh [--no-build]
# On Linux ARM64 it builds directly; it should be Ubuntu 22.04 (glibc 2.35, the package's floor). Anywhere else
# (macOS) it runs itself in Docker, in the image of tools/dist/portmaster/Dockerfile (Ubuntu 22.04 arm64), which it
# builds when missing. Env: JOBS, PM_BUILD_DIR (default build/portmaster), BUNDLE_ALLOW_DIRTY=1 (a trial from an
# uncommitted tree), PM_IMAGE (default sacred-native-portmaster).
#
# The runtime is built with SACRED_GLES (OpenGL ES 3.0) and without game code; SDL2, GLES/EGL, libstdc++ and the
# C library come from the handheld's firmware. The package ships FreeType, the pinned LGPL FFmpeg, the Bochs/SoftFloat
# library, the Liberation fonts and the wide menu pictures. The game module is not in it: the player exports it on a
# computer from their own Sacred.exe (sacred-gold --export-handheld), and runtime.info says which modules fit.
set -euo pipefail
cd "$(dirname "$0")/../../.."
root=$PWD
image="${PM_IMAGE:-sacred-native-portmaster}"

if [ "$(uname -s) $(uname -m)" != "Linux aarch64" ]; then
    command -v docker >/dev/null || { echo "make_package.sh: needs Linux ARM64 or Docker" >&2; exit 1; }
    docker image inspect "$image" >/dev/null 2>&1 ||
        docker build --platform linux/arm64 -t "$image" tools/dist/portmaster
    # The same absolute paths inside: build/ and dist/ may be links to directories elsewhere, and a submodule's git
    # directory lies outside the checkout.
    mkdir -p build dist
    mounts=()
    git_dir=$(cd "$(git rev-parse --git-common-dir)" && pwd -P)
    for path in "$root" "$(cd build && pwd -P)" "$(cd dist && pwd -P)" "$git_dir"; do
        mounts+=(-v "$path:$path")
    done
    exec docker run --rm --platform linux/arm64 "${mounts[@]}" -w "$root" \
        -e JOBS -e PM_BUILD_DIR -e BUNDLE_ALLOW_DIRTY \
        -e HOME=/tmp "$image" bash -c 'git config --global --add safe.directory "*" && exec "$0" "$@"' \
        tools/dist/portmaster/make_package.sh "$@"
fi

source tools/dist/bundle_common.sh
pm="${PM_BUILD_DIR:-build/portmaster}"
mkdir -p "$pm"
pm=$(cd "$pm" && pwd)
build=$pm/release deps=$pm/deps ffmpeg=$pm/ffmpeg
name=sacred-native-portmaster-aarch64
stage=$pm/stage
git update-index -q --refresh || true # in Docker the index holds the host's file times
bundle_require_clean_tree
if [ "${1:-}" != --no-build ]; then
    [ -e "$deps/prefix/lib/pkgconfig/freetype2.pc" ] ||
        SACRED_LINUX_DEPS_DIR=$deps SACRED_LINUX_DEPS_SDL2=0 bash tools/build_linux_deps.sh
    [ -e "$ffmpeg/prefix/lib/pkgconfig/libavcodec.pc" ] || SACRED_FFMPEG_DIR=$ffmpeg bash tools/build_ffmpeg.sh
    PKG_CONFIG_PATH=$deps/prefix/lib/pkgconfig cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DSACRED_GLES=ON -DSACRED_STRICT=ON -DSACRED_BUILD_GAME=ON -DSACRED_GAME_MODULE=ON -DSACRED_RELOCATABLE=ON \
        -DSACRED_QA=OFF -DSACRED_FFMPEG_PREFIX="$ffmpeg/prefix" -DSACRED_GENERATED_DIR="$build/no-shards"
    cmake --build "$build" --target sacred-native --parallel "${JOBS:-$(getconf _NPROCESSORS_ONLN)}"
fi

[ -x "$build/sacred-native" ] || { echo "missing $build/sacred-native" >&2; exit 1; }
rm -rf "$stage" "dist/$name.zip"
mkdir -p dist # a fresh checkout (CI) has none
port=$stage/sacrednative
mkdir -p "$port/libs.aarch64" "$port/licenses" "$port/fonts" "$port/gamedata" "$port/game-module"
install -m 755 "$build/sacred-native" "$port/sacred-native"
strip --strip-unneeded "$port/sacred-native" # the dynamic symbols stay: the game module links against them

# Libraries the handheld's firmware provides; everything else the runtime needs travels in libs.aarch64. Only the
# NEEDED entries are followed, never into a firmware library (the build machine's SDL2 pulls in its own world).
system='^(ld-linux-aarch64|libc|libm|libdl|libpthread|librt|libstdc\+\+|libgcc_s|libz|libSDL2-2\.0)\.so'
declare -A where bundled
while read -r soname arrow path _; do
    [ "$arrow" = "=>" ] && [ -f "$path" ] && where[$soname]=$path
done < <(LD_LIBRARY_PATH="$build:$ffmpeg/prefix/lib:$deps/prefix/lib" ldd "$build/sacred-native")
needed() { readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'; }
queue=($(needed "$build/sacred-native"))
while [ ${#queue[@]} -gt 0 ]; do
    soname=${queue[0]} queue=("${queue[@]:1}")
    [[ "$soname" =~ $system ]] || [ -n "${bundled[$soname]:-}" ] && continue
    [ -n "${where[$soname]:-}" ] || { echo "make_package.sh: $soname not found" >&2; exit 1; }
    real=$(readlink -f "${where[$soname]}")
    install -m 755 "$real" "$port/libs.aarch64/$soname"
    strip --strip-unneeded "$port/libs.aarch64/$soname" 2>/dev/null || true
    bundled[$soname]=$real
    queue+=($(needed "$real"))
done
unresolved=$(LD_LIBRARY_PATH="$port/libs.aarch64" ldd "$port/sacred-native" | grep 'not found' || true)
[ -z "$unresolved" ] || { echo "unresolved libraries: $unresolved" >&2; exit 1; }
for soname in "${!bundled[@]}"; do
    case "$soname" in
        libsacred_softfloat* | libfreetype* | libav* | libsw*) ;;
        *) echo "make_package.sh: unexpected library $soname (${bundled[$soname]})" >&2; exit 1 ;;
    esac
done

# glibc 2.35 at most, for every shipped binary.
newest=$(for f in "$port/sacred-native" "$port"/libs.aarch64/*; do objdump -T "$f"; done |
    grep -o 'GLIBC_[0-9.]*' | sort -u -V | tail -n1)
[ "$(printf '%s\n' "$newest" GLIBC_2.35 | sort -V | tail -n1)" = GLIBC_2.35 ] ||
    { echo "make_package.sh: the binaries need $newest, more than glibc 2.35" >&2; exit 1; }

# The module contract: game modules exported from the same sources (tools/launcher/build_game.py --source-stamp).
version=$(git describe --tags --always --dirty 2>/dev/null || echo unknown)
abi=$(sed -n 's/^#define SACRED_GAME_MODULE_ABI \([0-9]*\)u$/\1/p' runtime/modules/game_module.h)
recipe=$pm/recipe.json.gz
git show HEAD:data/recipe.json.gz > "$recipe"
source_stamp=$(python3 -I -B tools/launcher/build_game.py --recipe "$recipe" --source-stamp)
printf 'version=%s\nabi=%s\nsource=%s\n' "$version" "$abi" "$source_stamp" > "$port/runtime.info"

bundle_stage_flat "$port/menu-backgrounds" data/menu-backgrounds
for face in LiberationSans-Regular LiberationSans-Bold LiberationSans-Italic LiberationSerif-Regular \
            LiberationSerif-Bold LiberationMono-Regular; do
    install -m 644 "/usr/share/fonts/truetype/liberation/$face.ttf" "$port/fonts/"
done

# C.UTF-8 for the runtime's Unicode classes (GetStringTypeW and friends): firmwares without glibc locales
# (stock TrimUI) have none; the launcher points LOCPATH here.
mkdir -p "$port/locale"
cp -R /usr/lib/locale/C.utf8 "$port/locale/"

git show "HEAD:tools/dist/portmaster/Sacred Native.sh" > "$stage/Sacred Native.sh"
chmod 755 "$stage/Sacred Native.sh"
for f in port.json gameinfo.xml README.md; do git show "HEAD:tools/dist/portmaster/$f" > "$port/$f"; done
printf 'Copy your Sacred Gold 2.28 installation here: the folder that holds Sacred.exe, granny.dll and tincat2.dll.\n' \
    > "$port/gamedata/PUT_GAME_FILES_HERE.txt"
printf '%s\n%s\n' "Copy the game module exported on a computer here (sacred-gold --export-handheld):" \
    "libsacred_game.so and module.info, made by Sacred Native $version." > "$port/game-module/PUT_GAME_MODULE_HERE.txt"

# Licenses and notices.
lic=$port/licenses
git show HEAD:LICENSE > "$lic/LICENSE"
git show HEAD:THIRD_PARTY_NOTICES.md > "$lic/THIRD_PARTY_NOTICES.md"
git show HEAD:third_party/bochs/COPYING > "$lic/bochs-fpu-LGPL-2.1.txt"
git show HEAD:third_party/bochs/softfloat3e/COPYING.txt > "$lic/softfloat3e-BSD-3.txt"
git show HEAD:third_party/minimp3/LICENSE > "$lic/minimp3-LICENSE"
git show HEAD:third_party/recomp-kit/LICENSE > "$lic/recomp-kit-LICENSE"
git show HEAD:third_party/recomp-kit/NOTICE > "$lic/recomp-kit-NOTICE"
git show HEAD:third_party/dr_libs/ADMISSION.md > "$lic/dr_wav-ADMISSION.md"
git show HEAD:third_party/dr_libs/dr_wav.h | sed -n '/^\/\*/,$p' | sed -n '/ALTERNATIVE 1/,$p' > "$lic/dr_wav-LICENSE"
git show HEAD:third_party/stb/stb_image.h | sed -n '/^This software is available under 2 licenses/,$p' \
    > "$lic/stb-LICENSE"
for f in COPYING.LGPLv2.1 LICENSE.md; do cp "$ffmpeg/src/$f" "$lic/ffmpeg-$f"; done
bundle_stage_ffmpeg_source "$ffmpeg/prefix" "$lic"
cp "$deps/src/freetype/LICENSE.TXT" "$lic/freetype-LICENSE.TXT"
cp "$deps/src/freetype/docs/FTL.TXT" "$lic/freetype-FTL.TXT"
cp /usr/share/doc/fonts-liberation/copyright "$lic/liberation-fonts-copyright"
for f in "$lic"/*; do [ -s "$f" ] || { echo "make_package.sh: empty license file $f" >&2; exit 1; }; done
{ echo "Shipped shared libraries ($(date -u +%F)):"
  for s in $(printf '%s\n' "${!bundled[@]}" | sort); do printf '  %-28s %s\n' "$s" "$(basename "${bundled[$s]}")"; done
} > "$port/libs.aarch64/BUNDLED_LIBRARIES.txt"

# Nothing of the game, no path of the build machine.
if find "$stage" -iname 'Sacred.exe' -o -iname '*.dll' -o -name 'sacred_[0-9]*.c' -o -name '*.jsonl.gz' |
    grep . >/dev/null; then
    echo "make_package.sh: game-derived files in the package" >&2; exit 1
fi

leaks=$(LC_ALL=C grep -a -r -l -F -e "$root" "$stage" || true)
[ -z "$leaks" ] || { printf 'make_package.sh: build-machine paths in:\n%s\n' "$leaks" >&2; exit 1; }
(cd "$stage" && zip -q -r -X "$root/dist/$name.zip" "Sacred Native.sh" sacrednative)
du -sh "$stage" "dist/$name.zip"
echo "PORTMASTER_OK dist/$name.zip ($version)"
