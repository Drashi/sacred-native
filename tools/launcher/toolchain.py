"""Install the pinned fallback C compiler in a private cache, on demand.

No package manager, administrator privileges or system changes. The official archive is checked before extracting
into a temporary directory, pruned as in the offline bundle, and published by rename. Other launches share a lock.
The optional offline bundle calls the same installer, so pins and pruning have a single source.
"""
from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
import platform
import shutil
import sys
import tarfile
import tempfile
from pathlib import Path, PurePosixPath
from urllib.parse import urlparse

ROOT = Path(__file__).resolve().parents[2]
MANIFEST = ROOT / "data/toolchains.json"
ARCHIVE_LIMIT = 256 * 1024 * 1024
EXTRACT_LIMIT = 2 * 1024 * 1024 * 1024


def specification(system: str, machine: str) -> dict:
    machine = {"arm64": "aarch64", "AMD64": "x86_64"}.get(machine, machine)
    manifest = json.loads(MANIFEST.read_text())
    key = f"{system}-{machine}"
    if key not in manifest["archives"]:
        raise RuntimeError(f"no automatic C compiler is available for {key}; install a C compiler and retry")

    spec = dict(manifest["archives"][key], version=manifest["version"], system=system, machine=machine)
    spec["name"] = f"zig-{spec['version']}-{key}-{spec['sha256'][:12]}"
    spec["root"] = Path(urlparse(spec["url"]).path).name.removesuffix(".tar.xz")
    return spec


def download(spec: dict, archive: Path, report) -> None:
    # Imported only when needed: ordinary starts use neither networking nor a compiler.
    import urllib.request

    report("STEP download Downloading the C compiler (one-time setup)")
    digest = hashlib.sha256()
    received = 0
    with urllib.request.urlopen(spec["url"], timeout=30) as response, archive.open("xb") as file:
        if urlparse(response.geturl()).scheme != "https":
            raise RuntimeError("compiler download redirected away from HTTPS")

        total = int(response.headers.get("Content-Length", 0))
        if total < 0 or total > ARCHIVE_LIMIT:
            raise RuntimeError("compiler archive exceeds the download size limit")

        report(f"PROGRESS 0 {total}")
        while chunk := response.read(1024 * 1024):
            received += len(chunk)
            if received > ARCHIVE_LIMIT:
                raise RuntimeError("compiler archive exceeds the download size limit")

            digest.update(chunk)
            file.write(chunk)
            report(f"PROGRESS {received} {total}")

    if (total and received != total) or digest.hexdigest() != spec["sha256"]:
        raise RuntimeError("compiler archive is incomplete or its SHA-256 does not match; retry the download")


def unpack(archive: Path, destination: Path, spec: dict) -> None:
    total = 0
    with tarfile.open(archive, "r:xz") as tar:
        for member in tar:
            path = PurePosixPath(member.name)
            if path.is_absolute() or ".." in path.parts or not path.parts or path.parts[0] != spec["root"]:
                raise RuntimeError("compiler archive contains an invalid path")

            target = destination.joinpath(*path.parts[1:])
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            elif member.isfile() and len(path.parts) > 1:
                total += member.size
                if total > EXTRACT_LIMIT:
                    raise RuntimeError("compiler archive exceeds the extraction size limit")

                target.parent.mkdir(parents=True, exist_ok=True)
                with tar.extractfile(member) as source, target.open("xb") as file:
                    shutil.copyfileobj(source, file)

                target.chmod(0o755 if member.mode & 0o111 else 0o644)
            else:
                raise RuntimeError("compiler archive contains an unsupported entry")


def prune(root: Path, spec: dict) -> None:
    # Keep the host's C headers and the Linux ARM64 target used by --export-handheld.
    includes = {"aarch64-linux-gnu", "aarch64-linux-any", "any-linux-any", "generic-glibc"}
    if spec["system"] == "Darwin":
        includes.add("any-darwin-any")
    elif spec["machine"] == "x86_64":
        includes.update({"x86-linux-gnu", "x86-linux-any"})

    for path in (root / "lib/libc/include").iterdir():
        if path.name not in includes:
            shutil.rmtree(path)

    removed = ["lib/libc/" + name for name in ("mingw", "musl", "wasi", "freebsd", "netbsd", "openbsd")]
    removed += ["lib/" + name for name in ("libtsan", "libcxx", "libcxxabi", "docs", "build-web", "lldb", "init")]
    removed.append("doc")
    if spec["system"] != "Darwin":
        removed.append("lib/libc/darwin")

    for name in removed:
        path = root / name
        if path.is_dir():
            shutil.rmtree(path)


def ready(root: Path, spec: dict) -> bool:
    try:
        return (root / "compiler.json").read_text() == json.dumps(spec, sort_keys=True) and \
            (root / "zig").is_file() and os.access(root / "zig", os.X_OK) and \
            (root / "LICENSE").is_file() and (root / "lib/std/std.zig").is_file()
    except OSError:
        return False


def ensure_zig(cache: Path, report=print, *, system: str | None = None, machine: str | None = None) -> Path:
    spec = specification(system or platform.system(), machine or platform.machine())
    cache.mkdir(parents=True, exist_ok=True)
    destination = cache / spec["name"]
    with (cache / (spec["name"] + ".lock")).open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if ready(destination, spec):
            return destination / "zig"

        with tempfile.TemporaryDirectory(prefix=".zig-install-", dir=cache) as work:
            work = Path(work)
            archive, prepared = work / "archive.tar.xz", work / "compiler"
            download(spec, archive, report)
            report("STEP toolchain Preparing the C compiler")
            report("PROGRESS 0 0")
            prepared.mkdir()
            unpack(archive, prepared, spec)
            prune(prepared, spec)
            (prepared / "compiler.json").write_text(json.dumps(spec, sort_keys=True))
            if not ready(prepared, spec):
                raise RuntimeError("compiler archive is missing required files")

            if destination.is_symlink() or destination.is_file():
                destination.unlink()
            elif destination.exists():
                shutil.rmtree(destination)

            prepared.rename(destination)

    return destination / "zig"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--system", choices=["Darwin", "Linux"], default=platform.system())
    parser.add_argument("--machine", default=platform.machine())
    args = parser.parse_args()
    try:
        path = ensure_zig(args.cache, lambda line: print(line, file=sys.stderr, flush=True),
                          system=args.system, machine=args.machine)
        print(path.resolve())
        return 0
    except Exception as error:
        print(f"Cannot prepare the C compiler: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
