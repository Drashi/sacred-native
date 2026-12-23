"""Guest registers and flags in locals (tools/lift/promote.py).

Rule under test: where the context can be looked at, it holds every local that a path to that point has written since
the last full store or load; nothing else is stored."""
import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/lift"))
import promote  # noqa: E402

LOCAL = {field: name for name, field in promote.FIELD.items()}


def stored(line: str) -> set[str]:
    """The locals a line stores into the context."""
    return {LOCAL[field] for field in re.findall(r"(c->[a-z_]+(?:\[\d\])?) = (?:r\d|f\w\w)_[;,]", line)
            if field in LOCAL}


def translate(*lines: str) -> list[str]:
    return promote.body(list(lines))[0]


def test_a_return_stores_what_was_written_and_not_what_was_read() -> None:
    code = translate("c->r[0] = c->r[1];", "return;")
    assert stored(code[1]) == {"r0_"}


def test_a_store_is_not_repeated_behind_a_call() -> None:
    code = translate("c->r[0] = 1u;", "recomp_fault(c, 1);", "c->r[2] = 2u;", "return;")
    assert stored(code[1]) == {"r0_"}
    assert "r0_ = c->r[0];" in code[1] and "r2_ = c->r[2];" in code[1]
    assert stored(code[3]) == {"r2_"}


def test_paths_join_at_a_label() -> None:
    code = translate("if (c->eflags_zf) goto L_00001010;", "c->r[1] = 5u;", "L_00001010: ;", "c->r[2] = 1u;",
                     "return;")
    assert stored(code[4]) == {"r1_", "r2_"}


def test_a_loop_carries_its_writes_back_to_the_head() -> None:
    code = translate("L_00001000: ;", "recomp_fault(c, 1);", "c->r[3] -= 1u;", "if (c->r[3]) goto L_00001000;",
                     "return;")
    assert stored(code[1]) == {"r3_"}
    assert stored(code[4]) == {"r3_"}


def test_the_code_behind_a_goto_starts_from_its_label_only() -> None:
    code = translate("c->r[0] = 1u;", "goto L_00001020;", "L_00001010: ;", "return;", "L_00001020: ;", "return;")
    assert stored(code[3]) == set()
    assert stored(code[5]) == {"r0_"}


@pytest.mark.parametrize("branch", ["if (c->r[1]) { c->r[0] = 1u; recomp_fault(c, 1); }",
                                    "if (c->r[1]) recomp_fault(c, 1);",
                                    "if (c->r[1]) { if (c->r[2]) recomp_fault(c, 1); }",
                                    "if (c->r[1]) if (c->r[2]) recomp_fault(c, 1);"])
def test_a_store_on_one_side_of_a_branch_does_not_serve_the_other(branch: str) -> None:
    code = translate("c->r[3] = 1u;", branch, "return;")
    assert "r3_" in stored(code[1])
    assert "r3_" in stored(code[2])


def test_a_write_in_a_condition_counts_on_both_sides() -> None:
    for branch in ("if ((c->r[0] = c->r[1])) return;", "if ((c->r[0] = c->r[1])) { return; }"):
        code = translate(branch, "return;")
        assert stored(code[0]) == {"r0_"}
        assert stored(code[1]) == {"r0_"}


def test_an_assignment_around_an_expression_helper_is_still_to_be_stored() -> None:
    code = translate("c->eflags_cf = 1u;", "c->r[0] = shl32_f(c, c->r[1], 3);", "return;")
    assert stored(code[1]) == {"fcf_"}  # the helper reads and writes flags only
    assert code[1].index("c->eflags_cf = fcf_") < code[1].index("shl32_f(") < code[1].rindex("fcf_ = c->eflags_cf")
    assert "r0_" in stored(code[2])


def test_a_flag_helper_leaves_the_registers_alone() -> None:
    code = translate("c->r[0] = 1u;", "c->eflags_df = 1u;", "x87_compare(c, 1, 0);", "return;")
    assert stored(code[2]) == {"fdf_"}
    assert stored(code[3]) == {"r0_"}


def test_a_direct_call_stores_once_in_front_of_the_test() -> None:
    code = translate("c->r[4] -= 4;", "c->eip = 0x2000u;",
                     "if (RECOMP_DIRECT_OK(c)) { RECOMP_DIRECT_CALL(c, region_00002000); "
                     "if (RECOMP_DIRECT_BACK(c, 0x1005u)) goto L_00001005; }", "return;", "L_00001005: ;", "return;")
    call = code[2]
    assert stored(call) == {"r4_"} and call.index("c->r[4] = r4_") < call.index("RECOMP_DIRECT_OK")
    assert call.index("region_00002000") < call.index("r4_ = c->r[4]") < call.index("RECOMP_DIRECT_BACK")
    assert stored(code[3]) == set() and stored(code[5]) == set()


def test_waiting_for_the_x87_stores_on_the_error_path_only() -> None:
    code = translate("c->r[0] = 1u;", "x87_wait(c);", "return;")
    assert re.fullmatch(r"if \(RECOMP_UNLIKELY\(c->fpu_pending\)\) \{ .*c->r\[0\] = r0_; .*recomp_fpu_error\(c\);.*\}",
                        code[1])
    assert stored(code[2]) == {"r0_"}


def test_pure_helpers_and_comments_change_nothing() -> None:
    code = translate("c->r[0] = 1u; /* c->r[1] = 2u; return; */", "x87_push(c, 1);", "return;")
    assert code[0] == "r0_ = 1u; /* c->r[1] = 2u; return; */"
    assert code[1] == "x87_push(c, 1);"
    assert stored(code[2]) == {"r0_"}


def test_statements_the_pass_cannot_follow_are_refused() -> None:
    for line in ("while (c->r[0]) c->r[0]--;", "if (c->r[0]) c->r[1] = 1u; else c->r[2] = 1u;"):
        with pytest.raises(ValueError):
            translate(line, "return;")

    with pytest.raises(ValueError):
        translate("c->r[0] = recomp_unlisted(c, 1);")

    for transfer in ("CALL", "JUMP"):  # without the test that the store goes in front of
        with pytest.raises(ValueError):
            translate("c->r[0] = 1u;", f"RECOMP_DIRECT_{transfer}(c, region_00002000);")
