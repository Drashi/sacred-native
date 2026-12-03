# Cross build for Linux x86_64 on another Linux machine (an ARM64 one): clang with --target, lld, and the amd64
# sysroot that tools/build_x86_64_sysroot.sh assembles from Ubuntu's packages (no root needed). Test programs run
# through qemu-x86_64 (CMAKE_CROSSCOMPILING_EMULATOR), so ctest works in the cross build tree.
#   tools/build_x86_64_sysroot.sh
#   SACRED_TARGET_ARCH=x86_64 tools/build_linux_deps.sh   # -> build/linux-deps-x86_64/prefix
#   SACRED_TARGET_ARCH=x86_64 tools/build_ffmpeg.sh       # -> build/ffmpeg-x86_64/prefix
#   cmake -S . -B build/x86_64 --toolchain cmake/toolchain-x86_64-linux-gnu.cmake
# On an x86_64 machine none of this is needed: configure as usual (docs/ARCHITECTURE.md, "Platforms").
# Env: SACRED_X86_64_SYSROOT (default build/x86_64-sysroot/root).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
# Read again in every try_compile project, so it comes from the environment or this file's place, not the cache.
if(DEFINED ENV{SACRED_X86_64_SYSROOT})
    set(_sacred_sysroot "$ENV{SACRED_X86_64_SYSROOT}")
else()
    set(_sacred_sysroot "${CMAKE_CURRENT_LIST_DIR}/../build/x86_64-sysroot/root")
endif()
get_filename_component(_sacred_sysroot "${_sacred_sysroot}" REALPATH)
if(NOT EXISTS "${_sacred_sysroot}/usr/lib64/ld-linux-x86-64.so.2")
    message(FATAL_ERROR "No amd64 sysroot at ${_sacred_sysroot}: run tools/build_x86_64_sysroot.sh "
        "(or set SACRED_X86_64_SYSROOT)")
endif()
set(CMAKE_SYSROOT "${_sacred_sysroot}")
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_LINKER_TYPE LLD)
set(CMAKE_AR x86_64-linux-gnu-ar CACHE FILEPATH "")
set(CMAKE_RANLIB x86_64-linux-gnu-ranlib CACHE FILEPATH "")
set(CMAKE_STRIP x86_64-linux-gnu-strip CACHE FILEPATH "")
set(CMAKE_NM x86_64-linux-gnu-nm CACHE FILEPATH "")
set(CMAKE_OBJCOPY x86_64-linux-gnu-objcopy CACHE FILEPATH "")
# Libraries and headers from the sysroot only; programs (Python, pkg-config, qemu) from the build machine. The private
# SDL2/FreeType and FFmpeg prefixes are added to CMAKE_FIND_ROOT_PATH by CMakeLists.txt.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# pkg-config sees the sysroot's amd64 .pc files, never the build machine's. No PKG_CONFIG_SYSROOT_DIR here: the
# private prefixes name absolute paths of this machine (tools/build_linux_deps.sh sets it for SDL2's own build).
set(ENV{PKG_CONFIG_LIBDIR}
    "${_sacred_sysroot}/usr/lib/x86_64-linux-gnu/pkgconfig:${_sacred_sysroot}/usr/share/pkgconfig")
find_program(_sacred_qemu qemu-x86_64)
if(_sacred_qemu)
    # A CPU model the LLVM of older Mesa knows: on qemu's default and "max" models llvmpipe (LLVM 15) takes the host
    # for a 32-bit one and aborts ("64-bit code requested on a subtarget that doesn't support it").
    set(CMAKE_CROSSCOMPILING_EMULATOR "${_sacred_qemu};-cpu;Haswell;-L;${_sacred_sysroot}")
endif()
