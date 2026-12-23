"""Guest registers and flags of a region function in C locals.

The region code reads and writes the CPU context (c->r[], c->eflags_*) at every instruction. In locals the
compiler keeps them in host registers and drops dead flag computations. The context is brought up to date only
where something else can look at it: before a call that takes `c` and may read or change the context (a helper,
a direct call, a host call, a possible guest exception), after which the locals are loaded again, and before every
return. Stored there are only the locals that some path to that point has written since the context last held them
(_dirty), and only those the region uses are loaded again.

Helpers that touch only the x87/MMX/SSE state, guest memory or the scheduling budget are called without that
(PURE); a few write the flags only (FLAGS_OUT) and have just the flags stored and loaded again.

SACRED_SPILL_CHECK=1 generates code that compares every local it does not store with the context and aborts on a
difference.
"""
import os
import re
from typing import Final

_FLAG_NAMES: Final = ("cf", "zf", "sf", "of", "pf", "af", "df")
NAMES: Final = [f"r{i}_" for i in range(8)] + [f"f{f}_" for f in _FLAG_NAMES]
FIELD: Final = {**{f"r{i}_": f"c->r[{i}]" for i in range(8)}, **{f"f{f}_": f"c->eflags_{f}" for f in _FLAG_NAMES}}

# Read and write neither guest registers nor flags, and raise no guest exception (x87 exceptions are raised by
# x87_wait; a guest memory fault in any helper is fatal).
PURE: Final = frozenset("""
    recomp_source recomp_block recomp_tick RECOMP_DIRECT_OK RECOMP_DIRECT_BACK recomp_direct_target
    x87_get x87_set x87_push x87_load x87_binary x87_store x87_unary x87_to_integer x87_set_cw x87_emms
    fdrop fxch fstsw fxam ftag_put x87f_put x87f_enter x87f_spill
    mmx_get mmx_set mmx_enter simd_align xmm_f64 xmm_set_f64
""".split())
# Write flags (FCOMI, COMISS) and nothing else of the context.
FLAGS_OUT: Final = frozenset("x87_compare simd_float recomp_comis".split())
# Called where the context already holds the locals (_dirty checks that for the jump).
_STORED: Final = frozenset("RECOMP_DIRECT_JUMP recomp_fpu_error".split())

_REGISTER: Final = re.compile(r"c->r\[([0-7])\]")
_FLAG: Final = re.compile(r"c->eflags_(cf|zf|sf|of|pf|af|df)\b")
_CALL: Final = re.compile(r"\b([A-Za-z_][A-Za-z_0-9]*)\(c\s*[,)]")
_RETURN: Final = re.compile(r"\breturn\s*;")
_LOCAL: Final = re.compile(r"\b(r[0-7]_|f(?:cf|zf|sf|of|pf|af|df)_)")
_SELF_ASSIGN: Final = re.compile(r"(^\s*|[;{}]\s*)(r[0-7]_) = \2;")
# Where the context and the locals meet, "\x01<kind><number>\x02" in the text until _dirty() knows what is stale there:
#   X  store before leaving the function         R  load every local again
#   S  store before a call                       F  load the flags again
#   P  store the flags before a call             G  load the flags again, inside an expression
#   E  store before a call inside an expression; Q: the flags only
_MARK: Final = re.compile(r"\x01([A-Z])(\d+)\x02")
# The result type of a helper called inside an expression: the temporary that carries its value past the reload
# is declared with it, so the expression keeps the promotions it had with the call in place (ISO C has no
# statement expressions). Width suffix 8/16 is uint8_t/uint16_t, everything else in use returns uint32_t.
# Helpers whose result the region code uses inside an expression. None of them writes a guest register (they read
# and write flags, x86_get_eflags reads them, recomp_in reads a port), so only the flags are loaded again after
# the call: reloading a register inside the expression that assigns it would be an unsequenced modification.
EXPRESSION_HELPERS: Final = frozenset("""
    simd_float imul2_32_f imul2_16_f shld32_f shrd32_f x86_get_eflags recomp_in
    shl8_f shl16_f shl32_f shr8_f shr16_f shr32_f sar8_f sar16_f sar32_f
    rol8_f rol16_f rol32_f ror8_f ror16_f ror32_f rcl8_f rcl16_f rcl32_f rcr8_f rcr16_f rcr32_f
""".split())
_NARROW: Final = re.compile(r"(8|16)_f$")


def _result_type(name: str) -> str:
    m = _NARROW.search(name)
    return f"uint{m.group(1)}_t" if m else "uint32_t"


def _close(text: str, open_at: int) -> int:
    """Index just past the parenthesis that closes the one at open_at."""
    depth = 0
    for i in range(open_at, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                return i + 1

    raise ValueError(f"unbalanced call in {text!r}")


def _statement_position(text: str, start: int, end: int) -> bool:
    before = text[:start].rstrip()
    if not text[end:].lstrip().startswith(";"):
        return False

    if not before or before[-1] in "{;}" or re.search(r"\belse$", before):
        return True

    if before[-1] == ")":  # the body of an if/while without braces, not a cast
        depth = 0
        for i in range(len(before) - 1, -1, -1):
            depth += {")": 1, "(": -1}.get(before[i], 0)
            if depth == 0:
                return re.search(r"\b(if|while|for)\s*$", before[:i]) is not None

    return False


_DIRECT_OK: Final = re.compile(r"\bif \(RECOMP_DIRECT_OK\(c\)\)")
_X87_WAIT: Final = re.compile(r"\bx87_wait\(c\);")
CHECK: Final = os.environ.get("SACRED_SPILL_CHECK") == "1"
# What SACRED_SPILL_CHECK=1 adds in front of every shard.
CHECK_HELPER: Final = """#include <stdio.h>
#include <stdlib.h>
static __attribute__((noinline, cold, noreturn)) void recomp_stale_context(uint32_t eip, const char *name) {
    fprintf(stderr, "SPILL_CHECK the context's %s is stale, left at or behind %08x\\n", name, eip);
    abort();
}
"""


class _Marks:
    def __init__(self) -> None:
        self.count = 0

    def new(self, kind: str) -> str:
        self.count += 1
        return f"\x01{kind}{self.count}\x02"


def _line(code: str, temp: list[str], marks: _Marks) -> str:
    code = _REGISTER.sub(lambda m: f"r{m.group(1)}_", code)
    code = _FLAG.sub(lambda m: f"f{m.group(1)}_", code)
    # MOV EDI,EDI (a hot-patch point) or LEA ECX,[ECX]: in locals a self-assignment, which is a warning.
    code = _SELF_ASSIGN.sub(r"\1;", code)
    if "(c" not in code and "return" not in code:
        return code

    code = _RETURN.sub(lambda m: f"{{ {marks.new('X')} return; }}", code)
    # One store in front of the test serves the direct call or jump behind it and the return to the driver.
    code = _DIRECT_OK.sub(lambda m: f"{marks.new('X')} {m.group()}", code)
    # x87_wait() itself, so that only its rare branch stores and loads.
    code = _X87_WAIT.sub(lambda m: f"if (RECOMP_UNLIKELY(c->fpu_pending)) {{ {marks.new('S')} recomp_fpu_error(c); "
                                   f"{marks.new('R')} }}", code)
    for start, name in reversed([(m.start(), m.group(1)) for m in _CALL.finditer(code)]):
        if name in PURE or name in _STORED:
            continue

        end = _close(code, start + len(name))
        call = code[start:end]
        before, after = ("P", "F") if name in FLAGS_OUT else ("S", "R")
        if name == "RECOMP_DIRECT_CALL":  # behind RECOMP_DIRECT_OK
            semi = code.index(";", end)
            code = f"{code[:semi + 1]} {marks.new('R')}{code[semi + 1:]}"
        elif _statement_position(code, start, end):
            semi = code.index(";", end)
            code = f"{code[:start]}{{ {marks.new(before)} {call}; {marks.new(after)} }}{code[semi + 1:]}"
        else:
            if name not in EXPRESSION_HELPERS:
                raise ValueError(f"{name}: a helper called inside an expression must be in EXPRESSION_HELPERS")

            temp.append(_result_type(name))
            t = f"t{len(temp)}_"
            before = "E" if name == "recomp_in" else "Q"
            code = f"{code[:start]}({marks.new(before)}{t} = {call}, {marks.new('G')}{t}){code[end:]}"

    return code


# The parts of the statements that _dirty() follows. Every alternative begins with a plain character, which lets the
# regex engine skip ahead (this runs over the whole generated text).
_NAME: Final = r"(?:r[0-7]_|f(?:cf|zf|sf|of|pf|af|df)_)"
_TOKEN: Final = re.compile(
    r"(?P<mark>\x01[A-Z]\d+\x02)|(?P<label>[A-Z]_[0-9a-f]{8}(?=:))|goto (?P<goto>[A-Z]_[0-9a-f]{8})\b|"
    r"(?P<leave>return\b|RECOMP_DIRECT_JUMP\()|(?P<call>RECOMP_DIRECT_CALL\()|"
    r"(?P<if>if\b)|(?P<loop>(?:else|while|for|do|switch)\b)|"
    r"(?P<open>\{)|(?P<close>\})|(?P<semicolon>;)|"
    r"(?P<write>" + _NAME + r"\s*(?:(?:[-+*/%&|^]|<<|>>)?=(?!=)|\+\+|--)|(?:\+\+|--)\s*" + _NAME + ")")
_BIT: Final = {name: 1 << i for i, name in enumerate(NAMES)}
_FLAG_BITS: Final = sum(bit for name, bit in _BIT.items() if name.startswith("f"))


def _tokens(text: str) -> list[tuple[str, str, int]]:
    """(kind, name, value) in text order. An `if` becomes a token where its statement starts, behind what its condition
    writes: `branch` at an opening brace, `single` in front of any other statement."""
    tokens = []
    branches: set[int] = set()
    singles: list[int] = []
    for m in _TOKEN.finditer(text):
        kind, name, value = m.lastgroup, m.group(m.lastgroup), 0
        while singles and singles[0] <= m.start():
            tokens.append(("single", "", singles.pop(0)))

        if kind == "loop":
            raise ValueError(f"{name}: not expected in region code")

        if kind == "if":
            start = _close(text, text.index("(", m.end()))
            while text[start].isspace():
                start += 1

            if text[start] == "{":
                branches.add(start)
            else:
                singles.append(start)

            continue

        if kind == "mark":
            name, value = name[1], int(name[2:-1])
        elif kind == "write":
            value = _BIT[_LOCAL.search(name).group()]
        elif m.start() in branches:
            kind = "branch"

        tokens.append((kind, name, value))

    return tokens


def _dirty(text: str) -> dict[int, int]:
    """Number of each storing mark -> the locals (_BIT) that may differ from the context there: a forward fixed point
    over the region's statements. The context holds every local where the function is entered (at any label) and
    behind a mark that stores or loads all of them."""
    tokens = _tokens(text)
    at_label: dict[str, int] = {}
    result: dict[int, int] = {}
    changed = True
    while changed:
        changed = False
        state: int | None = 0  # None: not reached from above
        # Open statements: their kind and the state on the way past them.
        around: list[tuple[str, int | None]] = []
        for kind, name, value in tokens:
            if kind == "write":
                state = None if state is None else state | value
            elif kind == "mark":
                if name in "XSPEQ":
                    result[value] = (state or 0) & (_FLAG_BITS if name in "PQ" else -1)

                # Not behind E, Q and G: an assignment to the left of them in the expression takes place after them.
                if state is not None:
                    state = 0 if name in "XSR" else state & ~_FLAG_BITS if name in "PF" else state
            elif kind == "label":
                state = (state or 0) | at_label.get(name, 0)
            elif kind == "goto":
                if state is not None and state | at_label.get(name, 0) != at_label.get(name, 0):
                    at_label[name] = state | at_label.get(name, 0)
                    changed = True

                state = None
            elif kind in ("leave", "call"):
                if state:
                    raise ValueError(f"{name}: a local is not stored in front of it")

                state = None if kind == "leave" else state
            elif kind in ("single", "branch", "open"):
                around.append((kind, None if kind == "open" else state))
            else:  # a semicolon or a closing brace ends the statement, and every `single` it is the last part of
                if kind == "close":
                    state = _join(state, around.pop()[1])

                while around and around[-1][0] == "single":
                    state = _join(state, around.pop()[1])

        if around:
            raise ValueError("unbalanced statements in region code")

    return result


def _join(a: int | None, b: int | None) -> int | None:
    return b if a is None else a if b is None else a | b


def body(lines: list[str]) -> tuple[list[str], str]:
    """The region's statements with the context in locals, and the declarations that open the function."""
    temp: list[str] = []
    marks = _Marks()
    parts = [line.partition("/*") for line in lines]
    text = "\n".join(_line(code, temp, marks) for code, _, _ in parts)
    dirty = _dirty(text)
    present = set(_LOCAL.findall(text))
    used = [n for n in NAMES if n in present]
    reload = "".join(f"{n} = {FIELD[n]}; " for n in used)
    reload_flags = "".join(f"{n} = {FIELD[n]}; " for n in used if n.startswith("f"))

    def render(m: re.Match) -> str:
        kind, number = m.group(1), int(m.group(2))
        if kind in "RFG":
            code = reload if kind == "R" else reload_flags
        else:
            stale = dirty[number]
            code = "".join(f"{FIELD[n]} = {n}; " for n in used if stale & _BIT[n])
            if CHECK and kind in "XS":
                code += "".join(f'if ({FIELD[n]} != {n}) recomp_stale_context(c->eip, "{n}"); '
                                for n in used if not stale & _BIT[n])

        return code.replace("; ", ", ") if kind in "EQG" else code

    temps = "".join(f"{t} t{i + 1}_; " for i, t in enumerate(temp))
    code = _MARK.sub(render, text).split("\n")
    return ([line + mark + comment for line, (_, mark, comment) in zip(code, parts, strict=True)],
            "".join(f"uint32_t {n} = {FIELD[n]}; " for n in used) + temps)
