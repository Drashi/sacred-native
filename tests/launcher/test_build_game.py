"""The first-start cache tracks every shipped source/header input, independently of proprietary game files."""
import sys
from pathlib import Path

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
