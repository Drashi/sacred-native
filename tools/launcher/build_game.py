#!/usr/bin/env python3
"""Builds the game module (runtime/modules/game_module.h) on the player's machine: the launcher runs this once, and
again after an update. Nothing of the game is shipped: the C is generated from the recipe and the player's own
Sacred.exe, granny.dll and tincat2.dll, then compiled into one shared library the runtime loads.

    build_game.py --assets GAME --recipe recipe.json.gz --out DIR [--cc CC]... [--jobs N] [--qa 0|1]
                  [--target aarch64-linux] [--toolchain-cache DIR]
    build_game.py --recipe recipe.json.gz --source-stamp

--target aarch64-linux builds the module for a Linux ARM64 handheld on another machine (tools/dist/portmaster/):
the handheld has too little memory to translate and compile it. Only a compiler that produces aarch64 ELF code is
taken: `zig cc` gets `-target aarch64-linux-gnu.2.35` (glibc 2.35, the PortMaster package's floor), and on a Linux
ARM64 machine the system compiler qualifies as it is. DIR/module.info then names the target, the module ABI and the
source stamp; --source-stamp prints that stamp alone, so a runtime package can say which modules match it.

--cc names a C compiler command ("cc", "zig cc"); given several times, the first one that compiles and links a
probe with the module's flags is used, so the system compiler can go first and an offline Zig after it. The
default is $CC, else cc. With --toolchain-cache, a pinned Zig is downloaded there only when no candidate works.
An up-to-date module runs without checking for a compiler or making network requests.

Progress goes to stdout, one line each, for the launcher to show:
    COMPILER <command>          the compiler chosen
    STEP <name> <text>          verify | generate | compile | link
    PROGRESS <done> <total>
    DONE <path of the module>
    ERROR <text>
The module is DIR/libsacred_game.so (.dylib on macOS); DIR/module.stamp holds the hash of every input, and an up to
date module is not rebuilt.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import platform
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/lift"))
sys.path.insert(0, str(ROOT / "tools/launcher"))
import recipe as RECIPE  # noqa: E402
import toolchain  # noqa: E402

# The compile contract of the CMake game module (CMakeLists.txt, SACRED_GAME_MODULE): keep the two in step.
DEFINES = ["-DRECOMP_MMU_GUEST=1", "-DRECOMP_NO_STORE_HOOKS=1", "-DSACRED_DRIVER_CHECKPOINTS=1"]
FLAGS = ["-std=gnu11", "-O1", "-g0", "-fexceptions", "-fno-fast-math", "-ffp-contract=off", "-fPIC",
         "-fvisibility=hidden", "-w"]
INCLUDES = [".", "third_party/recomp-kit/runtime", "third_party/bochs", "third_party/bochs/softfloat3e/include"]
# Inputs besides the recipe and the player's files that change the module.
INPUT_FILES = ["tools/launcher/build_game.py", "tools/launcher/toolchain.py", "data/toolchains.json",
               "tools/lift/generate.py", "tools/lift/recipe.py",
               "tools/lift/resolution.py", "tools/lift/resolution_sites.json", "tools/lift/x87_fast.py",
               "tools/lift/promote.py",
               "runtime/sacred/native.c", "runtime/sacred/tile_row.c", "runtime/granny/native.c",
               "runtime/modules/game_module.h", "runtime/modules/resolution_table.h",
               "third_party/recomp-kit/runtime/x86.h", "third_party/recomp-kit/runtime/seh.h",
               "third_party/recomp-kit/runtime/intrinsics.h", "third_party/recomp-kit/tools/game_config.py",
               "third_party/bochs/config.h", "data/entry-targets.json", "data/entry-cpuid.json"]
INPUT_GLOBS = ["third_party/recomp-kit/tools/recomp/*.py", "runtime/cpu/*.h",
               "third_party/bochs/softfloat3e/include/**/*.h"]


def say(*words: object) -> None:
    print(*words, flush=True)


# Cross targets: name -> (system, machine, zig target, ELF e_machine).
TARGETS = {"aarch64-linux": ("Linux", "aarch64", "aarch64-linux-gnu.2.35", 0xB7)}
HOST_MACHINE = {"arm64": "aarch64", "AMD64": "x86_64"}.get(platform.machine(), platform.machine())


class Target:
    def __init__(self, name: str | None):
        self.name = name
        if name is None:
            self.system, self.machine, self.zig, self.elf = platform.system(), HOST_MACHINE, None, None
        else:
            self.system, self.machine, self.zig, self.elf = TARGETS[name]

        self.cross = (self.system, self.machine) != (platform.system(), HOST_MACHINE)

    def module_name(self) -> str:
        return "libsacred_game.dylib" if self.system == "Darwin" else "libsacred_game.so"

    def compiler(self, cc: list[str]) -> list[str] | None:
        """The command for this target, or None when the compiler cannot produce it."""
        if not self.cross:
            return cc

        if os.path.basename(cc[0]) in ("zig", "zig.exe") and cc[1:2] == ["cc"]:
            return [*cc, "-target", self.zig]

        return None

    def produced_by(self, library: Path) -> bool:
        """Whether a linked library is code for this target (checked for cross builds only)."""
        if self.elf is None:
            return True

        head = library.read_bytes()[:20]
        return head[:4] == b"\x7fELF" and int.from_bytes(head[18:20], "little") == self.elf


def supports(cc: list[str], flag: str, work: Path) -> bool:
    probe = work / "probe.c"
    probe.write_text("int x;\n")
    result = subprocess.run([*cc, flag, "-c", str(probe), "-o", str(work / "probe.o")],
                            capture_output=True)
    for name in ("probe.c", "probe.o"):
        (work / name).unlink(missing_ok=True)

    return result.returncode == 0


def developer_tools() -> bool:
    """macOS: whether Xcode or its command line tools are installed."""
    try:
        return subprocess.run(["xcode-select", "-p"], capture_output=True, timeout=30).returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


def usable(cc: list[str], work: Path, target: Target) -> bool:
    """Whether a compiler builds a shared library with the module's flags (and exists at all)."""
    if platform.system() == "Darwin" and "/" not in cc[0] and not developer_tools():
        return False  # /usr/bin/cc and friends are stubs that open the installer of the command line tools

    probe = work / "probe.c"
    probe.write_text("#include <stdint.h>\n#include <string.h>\n#include <math.h>\n"
                     "__attribute__((visibility(\"default\"))) uint64_t probe(double x) "
                     "{ char b[8]; memcpy(b, &x, 8); return (uint64_t)b[0] + (uint64_t)floor(x); }\n")
    try:
        compiled = subprocess.run([*cc, *FLAGS, *DEFINES, "-c", str(probe), "-o", str(work / "probe.o")],
                                  capture_output=True, timeout=300)
        if compiled.returncode:
            return False

        link = [*cc, "-shared", "-o", str(work / "probe.so"), str(work / "probe.o")]
        if target.system == "Darwin":
            link[len(cc):len(cc) + 1] = ["-dynamiclib", "-undefined", "dynamic_lookup"]

        if subprocess.run(link, capture_output=True, timeout=300).returncode:
            return False

        return target.produced_by(work / "probe.so")
    except (OSError, subprocess.TimeoutExpired):
        return False
    finally:
        for name in ("probe.c", "probe.o", "probe.so"):
            (work / name).unlink(missing_ok=True)


def source_stamp(recipe: Path) -> str:
    """The hash of everything the module is made from besides the player's files and the compiler: the translator,
    the headers and stand-ins the generated code compiles with, and the recipe. A runtime built from the same sources
    loads a module with the same stamp."""
    digest = hashlib.sha256()
    paths = {ROOT / name for name in INPUT_FILES}
    for pattern in INPUT_GLOBS:
        paths.update(ROOT.glob(pattern))

    for path in sorted(paths):
        digest.update(path.relative_to(ROOT).as_posix().encode() + b"\0" + path.read_bytes())

    digest.update(recipe.read_bytes())
    return digest.hexdigest()


def stamp_of(args: argparse.Namespace, target: Target) -> str:
    digest = hashlib.sha256(source_stamp(args.recipe).encode())
    # A compatible module needs no compiler to run, including after the compiler has been removed or updated.
    digest.update(" ".join(FLAGS + DEFINES).encode() + f"qa={args.qa}".encode())
    digest.update(f"target={target.name or 'host'}-{target.system}-{target.machine}".encode())

    return digest.hexdigest()


def select_compiler(args: argparse.Namespace, target: Target, out: Path) -> list[str]:
    if args.toolchain_cache is not None:
        cache = str((args.toolchain_cache / "compiler-cache").resolve())
        os.environ.setdefault("ZIG_GLOBAL_CACHE_DIR", cache)
        os.environ.setdefault("ZIG_LOCAL_CACHE_DIR", cache)

    candidates = args.cc or [os.environ.get("CC") or "cc"]
    for candidate in candidates:
        words = shlex.split(candidate)
        command = target.compiler(words) if words else None
        if command and usable(command, out, target):
            return command

    if args.toolchain_cache is not None:
        compiler = toolchain.ensure_zig(args.toolchain_cache, lambda line: say(line))
        command = target.compiler([str(compiler), "cc"])
        if command and usable(command, out, target):
            return command

        raise RuntimeError("the downloaded C compiler cannot build the game module on this system")

    wanted = f" for {target.name}" if target.cross else ""
    raise RuntimeError(f"no working C compiler{wanted} (tried " + ", ".join(candidates) + ")")


def module_abi() -> int:
    for line in (ROOT / "runtime/modules/game_module.h").read_text().splitlines():
        if line.startswith("#define SACRED_GAME_MODULE_ABI "):
            return int(line.split()[2].rstrip("uU"))

    raise RuntimeError("SACRED_GAME_MODULE_ABI not found")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--assets", type=Path)
    parser.add_argument("--recipe", type=Path, required=True)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--target", choices=sorted(TARGETS))
    parser.add_argument("--source-stamp", action="store_true")
    parser.add_argument("--cc", action="append", default=[])
    parser.add_argument("--toolchain-cache", type=Path, help="download the fallback C compiler here when needed")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--qa", type=int, default=0)
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()
    if args.source_stamp:
        print(source_stamp(args.recipe))
        return 0

    if args.assets is None or args.out is None:
        parser.error("--assets and --out are required")

    target = Target(args.target)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    module = out / target.module_name()
    try:
        say("STEP verify Checking the game files")
        for name, (filename, listing) in RECIPE.load(args.recipe).items():
            source = args.assets / filename
            if not source.is_file():
                raise RuntimeError(f"{filename} is missing in {args.assets}")

            if RECIPE.digest(source) != listing.sha256:
                raise RuntimeError(f"{filename} is not the supported version (Sacred Gold 2.28, English)")

        stamp = stamp_of(args, target)
        stamp_file = out / "module.stamp"
        if not args.force and module.is_file() and stamp_file.is_file() and stamp_file.read_text().strip() == stamp:
            say("DONE", module)
            return 0

        cc = select_compiler(args, target, out)
        say("COMPILER", shlex.join(cc))
        say("STEP generate Translating the game code")
        generated = out / "generated"
        env = dict(os.environ, SACRED_ASSETS=str(args.assets), SACRED_RECIPE=str(args.recipe.resolve()),
                   SACRED_GENERATED_DIR=str(generated))
        # -B passes on (the launchers run this with it): no __pycache__ inside the bundle or the macOS app.
        no_bytecode = ["-B"] if sys.dont_write_bytecode else []
        result = subprocess.run([sys.executable, *no_bytecode, str(ROOT / "tools/lift/generate.py")], env=env,
                                capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError("translation failed:\n" + (result.stderr or result.stdout)[-2000:])

        sources = [Path(p) for p in (generated / "sources.cmake").read_text().split('"')[1::2]]
        sources += [ROOT / "runtime/sacred/native.c", ROOT / "runtime/sacred/tile_row.c"]

        flags = list(FLAGS)
        if target.machine == "aarch64" and supports(cc, "-mno-outline", out):
            flags.append("-mno-outline")  # see CMakeLists.txt: the outliner costs 40% of game-thread time

        if args.qa:
            flags.append("-DSACRED_QA=1")

        includes = [f"-I{ROOT / directory}" for directory in INCLUDES]
        objects = out / "objects"
        objects.mkdir(exist_ok=True)
        say("STEP compile Compiling")
        say("PROGRESS 0", len(sources))

        def compile_one(source: Path) -> Path:
            output = objects / (source.parent.name + "_" + source.stem + ".o")
            command = [*cc, *flags, *DEFINES, *includes, "-c", str(source), "-o", str(output)]
            done = subprocess.run(command, capture_output=True, text=True)
            if done.returncode:
                raise RuntimeError(f"compiling {source.name} failed:\n{done.stderr[-2000:]}")

            return output

        built = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
            for count, built_object in enumerate(pool.map(compile_one, sources), 1):
                built.append(built_object)
                say("PROGRESS", count, len(sources))

        say("STEP link Linking")
        listing = out / "objects.txt"
        listing.write_text("\n".join(shlex.quote(str(p)) for p in built) + "\n")
        link = [*cc, "-shared", "-o", str(module) + ".tmp", f"@{listing}"]
        if target.system == "Darwin":
            link[len(cc):len(cc) + 1] = ["-dynamiclib", "-undefined", "dynamic_lookup"]

        done = subprocess.run(link, capture_output=True, text=True)
        if done.returncode:
            raise RuntimeError("linking failed:\n" + done.stderr[-2000:])

        os.replace(str(module) + ".tmp", module)
        if target.name:
            (out / "module.info").write_text(f"target={target.name}\nabi={module_abi()}\nqa={args.qa}\n"
                                             f"source={source_stamp(args.recipe)}\n")

        stamp_file.write_text(stamp + "\n")
        say("DONE", module)
        return 0
    except Exception as error:  # the launcher shows the text
        for line in str(error).splitlines() or [repr(error)]:
            say("ERROR", line)

        return 1


if __name__ == "__main__":
    sys.exit(main())
