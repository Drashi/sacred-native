"""The first-start cache tracks every shipped source/header input, independently of proprietary game files."""
import sys
import hashlib
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/launcher"))
import build_game  # noqa: E402

GLOB_INPUTS = ["third_party/recomp-kit/tools/recomp/translate.py", "runtime/cpu/types.h",
               "third_party/bochs/softfloat3e/include/softfloat_types.h",
               "third_party/bochs/softfloat3e/include/nested/fixture.h"]


@pytest.fixture
def sources(tmp_path, monkeypatch):
    for name in build_game.INPUT_FILES + GLOB_INPUTS:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"synthetic input\n")

    recipe = tmp_path / "recipe.json.gz"
    recipe.write_bytes(b"synthetic recipe\n")
    monkeypatch.setattr(build_game, "ROOT", tmp_path)
    return tmp_path, recipe


@pytest.mark.parametrize("name", build_game.INPUT_FILES + GLOB_INPUTS)
def test_source_and_header_changes_invalidate_cache(sources, name):
    root, recipe = sources
    before = build_game.source_stamp(recipe)
    (root / name).write_bytes(b"changed input\n")
    assert build_game.source_stamp(recipe) != before


def test_recipe_changes_invalidate_cache(sources):
    _, recipe = sources
    before = build_game.source_stamp(recipe)
    recipe.write_bytes(b"changed recipe\n")
    assert build_game.source_stamp(recipe) != before


def test_input_names_and_new_headers_invalidate_cache(sources):
    root, recipe = sources
    before = build_game.source_stamp(recipe)
    header = root / "runtime/cpu/added.h"
    header.write_bytes(b"synthetic input\n")
    added = build_game.source_stamp(recipe)
    assert added != before
    header.rename(header.with_name("renamed.h"))
    assert build_game.source_stamp(recipe) != added


def test_unrelated_files_do_not_invalidate_cache(sources):
    root, recipe = sources
    before = build_game.source_stamp(recipe)
    (root / "README.md").write_text("documentation only\n")
    assert build_game.source_stamp(recipe) == before


def test_existing_compiler_prevents_download(tmp_path, monkeypatch):
    args = SimpleNamespace(cc=["gcc", "clang"], toolchain_cache=tmp_path / "cache")
    monkeypatch.setattr(build_game, "usable", lambda cc, *rest: cc == ["gcc"])
    monkeypatch.setattr(build_game.toolchain, "ensure_zig", lambda *a: pytest.fail("unexpected download"))
    assert build_game.select_compiler(args, build_game.Target(None), tmp_path) == ["gcc"]


def test_downloaded_compiler_is_used_only_after_candidates_fail(tmp_path, monkeypatch):
    compiler = tmp_path / "zig"
    args = SimpleNamespace(cc=["missing-cc"], toolchain_cache=tmp_path / "cache")
    attempted = []

    def usable(cc, *rest):
        attempted.append(cc)
        return cc == [str(compiler), "cc"]

    monkeypatch.setattr(build_game, "usable", usable)
    monkeypatch.setattr(build_game.toolchain, "ensure_zig", lambda *a: compiler)
    assert build_game.select_compiler(args, build_game.Target(None), tmp_path) == [str(compiler), "cc"]
    assert attempted == [["missing-cc"], [str(compiler), "cc"]]


def test_developer_build_without_download_flag_stays_offline(tmp_path, monkeypatch):
    args = SimpleNamespace(cc=["missing-cc"], toolchain_cache=None)
    monkeypatch.setattr(build_game, "usable", lambda *a: False)
    with pytest.raises(RuntimeError, match="no working C compiler"):
        build_game.select_compiler(args, build_game.Target(None), tmp_path)


def test_handheld_export_uses_the_downloaded_cross_compiler(tmp_path, monkeypatch):
    monkeypatch.setattr(build_game.platform, "system", lambda: "Darwin")
    target = build_game.Target("aarch64-linux")
    compiler = tmp_path / "zig"
    expected = [str(compiler), "cc", "-target", "aarch64-linux-gnu.2.35"]
    monkeypatch.setattr(build_game.toolchain, "ensure_zig", lambda *a: compiler)
    monkeypatch.setattr(build_game, "usable", lambda cc, *rest: cc == expected)
    args = SimpleNamespace(cc=["cc"], toolchain_cache=tmp_path / "cache")
    assert build_game.select_compiler(args, target, tmp_path) == expected


def test_cached_module_needs_no_compiler_or_network(sources, monkeypatch, capsys):
    root, recipe = sources
    assets, out = root / "game", root / "module"
    assets.mkdir()
    out.mkdir()
    (assets / "Sacred.exe").write_bytes(b"synthetic game fixture")
    listing = SimpleNamespace(sha256=hashlib.sha256((assets / "Sacred.exe").read_bytes()).hexdigest())
    monkeypatch.setattr(build_game.RECIPE, "load", lambda path: {"sacred": ("Sacred.exe", listing)})
    args = SimpleNamespace(recipe=recipe, qa=0)
    target = build_game.Target(None)
    (out / target.module_name()).write_bytes(b"synthetic module fixture")
    (out / "module.stamp").write_text(build_game.stamp_of(args, target))
    monkeypatch.setattr(build_game, "select_compiler", lambda *a: pytest.fail("cached module must not need a compiler"))
    argv = ["build_game.py", "--assets", str(assets), "--recipe", str(recipe), "--out", str(out),
            "--toolchain-cache", str(root / "toolchains")]
    monkeypatch.setattr(sys, "argv", argv)
    assert build_game.main() == 0
    assert "DONE " in capsys.readouterr().out
    assert not (root / "toolchains").exists()
    listing.sha256 = "unsupported"
    assert build_game.main() == 1
    assert "not the supported version" in capsys.readouterr().out
