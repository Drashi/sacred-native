"""Private compiler setup on synthetic archives; no network or installed compiler is needed."""
import concurrent.futures
import hashlib
import io
import sys
import tarfile
from pathlib import Path
from unittest.mock import patch

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/launcher"))
import toolchain  # noqa: E402


def archive(entries):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:xz") as tar:
        for name, body, kind in entries:
            member = tarfile.TarInfo(name)
            member.mode = 0o755 if name.endswith("/zig") else 0o644
            member.type = kind
            member.size = len(body) if kind == tarfile.REGTYPE else 0
            tar.addfile(member, io.BytesIO(body) if kind == tarfile.REGTYPE else None)

    return out.getvalue()


@pytest.fixture
def package(monkeypatch):
    root = "zig-synthetic"
    names = ["zig", "LICENSE", "lib/std/std.zig", "lib/libc/include/any-darwin-any/header.h",
             "lib/libc/include/aarch64-linux-gnu/header.h", "lib/libc/include/unused/header.h", "doc/unused.txt"]
    entries = [(root + "/" + name, b"synthetic\n", tarfile.REGTYPE) for name in names]
    body = archive(entries)
    spec = {"root": root, "name": "zig-test-Darwin-aarch64", "version": "test", "system": "Darwin",
            "machine": "aarch64", "url": "https://example.invalid/compiler.tar.xz",
            "sha256": hashlib.sha256(body).hexdigest()}
    monkeypatch.setattr(toolchain, "specification", lambda *args: spec)
    return spec, body, entries


class Response(io.BytesIO):
    def __init__(self, body, *, length=None, url="https://example.invalid/compiler.tar.xz"):
        super().__init__(body)
        self.headers = {"Content-Length": str(len(body) if length is None else length)}
        self.url = url

    def geturl(self):
        return self.url


def test_install_verified_compiler_and_reuse_offline(tmp_path, package):
    spec, body, _ = package
    messages = []
    with patch("urllib.request.urlopen", side_effect=lambda *a, **k: Response(body)) as request:
        compiler = toolchain.ensure_zig(tmp_path, messages.append)
        assert request.call_count == 1

    assert compiler.is_file() and compiler.stat().st_mode & 0o111
    assert toolchain.ready(compiler.parent, spec)
    assert (compiler.parent / "LICENSE").is_file()
    assert not (compiler.parent / "doc").exists()
    assert not (compiler.parent / "lib/libc/include/unused").exists()
    assert (compiler.parent / "lib/libc/include/aarch64-linux-gnu/header.h").is_file()
    assert any(line.startswith("PROGRESS ") for line in messages)
    with patch("urllib.request.urlopen", side_effect=AssertionError("offline cache must not download")):
        assert toolchain.ensure_zig(tmp_path) == compiler


@pytest.mark.parametrize("kind", ["checksum", "truncated", "size", "redirect", "connection"])
def test_failed_download_is_retryable(tmp_path, package, monkeypatch, kind):
    spec, body, _ = package
    if kind == "checksum":
        spec["sha256"] = "0" * 64
    elif kind == "size":
        monkeypatch.setattr(toolchain, "ARCHIVE_LIMIT", 1)

    response = Response(body, length=len(body) + 1 if kind == "truncated" else None,
                        url="http://example.invalid/compiler" if kind == "redirect" else spec["url"])
    with patch("urllib.request.urlopen", side_effect=OSError("connection failed") if kind == "connection" else None,
               return_value=response):
        with pytest.raises((RuntimeError, OSError)):
            toolchain.ensure_zig(tmp_path, lambda line: None)

    assert not (tmp_path / spec["name"]).exists()
    assert not list(tmp_path.glob(".zig-install-*"))
    spec["sha256"] = hashlib.sha256(body).hexdigest()
    monkeypatch.setattr(toolchain, "ARCHIVE_LIMIT", len(body) + 1)
    with patch("urllib.request.urlopen", return_value=Response(body)):
        assert toolchain.ensure_zig(tmp_path, lambda line: None).is_file()


@pytest.mark.parametrize("name,kind", [("/absolute", tarfile.REGTYPE),
                                       ("zig-synthetic/../escape", tarfile.REGTYPE),
                                       ("different-root/file", tarfile.REGTYPE),
                                       ("zig-synthetic/link", tarfile.SYMTYPE),
                                       ("zig-synthetic/hard", tarfile.LNKTYPE)])
def test_invalid_archive_entries_are_rejected(tmp_path, package, name, kind):
    spec, _, entries = package
    body = archive(entries + [(name, b"x", kind)])
    spec["sha256"] = hashlib.sha256(body).hexdigest()
    with patch("urllib.request.urlopen", return_value=Response(body)):
        with pytest.raises(RuntimeError):
            toolchain.ensure_zig(tmp_path, lambda line: None)

    assert not (tmp_path / spec["name"]).exists()
    assert not (tmp_path / "escape").exists()


def test_extraction_limit_and_missing_files(tmp_path, package, monkeypatch):
    spec, body, _ = package
    monkeypatch.setattr(toolchain, "EXTRACT_LIMIT", 1)
    with patch("urllib.request.urlopen", return_value=Response(body)):
        with pytest.raises(RuntimeError, match="extraction size"):
            toolchain.ensure_zig(tmp_path, lambda line: None)

    assert not (tmp_path / spec["name"]).exists()


def test_missing_required_compiler_files_are_not_published(tmp_path, package):
    spec, _, entries = package
    body = archive([entry for entry in entries if not entry[0].endswith("/zig")])
    spec["sha256"] = hashlib.sha256(body).hexdigest()
    with patch("urllib.request.urlopen", return_value=Response(body)):
        with pytest.raises(RuntimeError, match="missing required files"):
            toolchain.ensure_zig(tmp_path, lambda line: None)

    assert not (tmp_path / spec["name"]).exists()


def test_incomplete_cached_install_is_replaced(tmp_path, package):
    spec, body, _ = package
    destination = tmp_path / spec["name"]
    destination.mkdir()
    (destination / "partial").write_text("interrupted installation")
    with patch("urllib.request.urlopen", return_value=Response(body)):
        compiler = toolchain.ensure_zig(tmp_path, lambda line: None)

    assert toolchain.ready(compiler.parent, spec)
    assert not (compiler.parent / "partial").exists()


def test_simultaneous_requests_share_one_download(tmp_path, package):
    _, body, _ = package
    with patch("urllib.request.urlopen", side_effect=lambda *a, **k: Response(body)) as request:
        with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
            paths = list(pool.map(lambda _: toolchain.ensure_zig(tmp_path, lambda line: None), range(3)))

    assert len(set(paths)) == 1 and request.call_count == 1


@pytest.mark.parametrize("system,machine", [("Darwin", "arm64"), ("Linux", "aarch64"), ("Linux", "x86_64")])
def test_pinned_platforms(system, machine):
    spec = toolchain.specification(system, machine)
    assert spec["url"].startswith("https://ziglang.org/download/" + spec["version"] + "/")
    assert len(bytes.fromhex(spec["sha256"])) == 32
    assert "/" not in spec["name"] and ".." not in spec["name"]


def test_unsupported_host_has_a_clear_error():
    with pytest.raises(RuntimeError, match="no automatic C compiler"):
        toolchain.specification("Unsupported", "unknown")
