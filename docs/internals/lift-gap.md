## Jump-table lift gap (fixed 2026-10-16)

Symptoms: `missing compiled guest target 0x530c9f` (source 0x530665, `jmp [ecx*4+0x536ccc]`) and
`0x531dc8` (source 0x52ec4f) because case labels reachable only through a jump table were never instruction starts.

Findings
- The committed recipe (`tools/lift/export_exe.sh`) already reproduced the shipped export
  (blocks_ir_sha256 8006a84c..., 1,289,727 instructions). The earlier "20,226 fewer instructions" came from
  adding `table:` specs: `AdmitObservedEntry` threw on the first target (Ghidra had typed code bytes as a
  data dword, so `disassemble()` silently did nothing), and `analyzeHeadless` still exits 0 and exports after
  a pre-script error, which dropped the later `vtables`/`immediates` passes.
- Fixes: the script clears mis-typed data at an admitted target; `export_exe.sh` fails with
  `EXPORT_SCRIPT_FAILED` on any `SCRIPT ERROR`; `tools/lift/check_export.sh` regenerates from a clean run
  and compares with `tools/lift/export-sacred.sha256`.
- `tools/lift/sweep_jump_tables.py` sweeps every `[reg*4+imm]` code-pointer table (864 aligned tables; unaligned
  runs are coincidental data). The shipped export had 9 tables (23 targets) with non-start targets; admitting
  them exposed 3 nested second-level tables, admitted in the same recipe (12 `table:` specs, fixpoint reached).
  Result: 0 missing targets, 7,817 table targets all compiled.

Hashes: old blocks_ir_sha256 8006a84ccaa2af58e504c795d9a5101a2a53a3e2e02141fc75b7c46c24652b1c (1,289,727
instructions); new 83baa0c80a47f6bca8fc28e6dc800804bd73fa3f424faeff48c2ed041ade3653 (1,293,705).

Static proof: `python3 -I tools/lift/sweep_jump_tables.py --dispatch build/game/generated/sacred --prove 0x531dc8 0x530c9f`
prints `targets_not_compiled=0` and, for both targets, `instruction_start=True compiled_dispatch=True`.
Not covered: tables filled at run time and unaligned or non-`*4` index forms.

## Stray decode inside a CALL (2026-12-03)

Symptom: `missing compiled guest target 0x53475e (source 0x43b21f, not_admitted)` after a long in-world session.
`0x43b21f` is the `ret 0xc` of the function called at 0x534756; the region resumes at 0x53475b and leaves to
0x53475e, which was never an instruction start.

Findings
- The bytes are `call 0x559bf0` at 0x53475e (`e8 8d 54 02 00`). A `.data` dword at rva 0x54b619 holds 0x53475f,
  so the shipped export had a stray `lea edx, [edx+eax]` at 0x53475f, and Ghidra never decoded the CALL it overlaps:
  the listing jumped from `mov ecx, ebp` (ends 0x53475e) to 0x53475f.
- `tools/lift/sweep_fallthrough.py` lists every exported instruction whose fall-through is not an instruction
  start. The shipped export had five: 0x53475c (this crash), 0x4d0047 (`call 0x6342c0` returns to 0x4d004c, but a
  stray `or eax, 0xab4490` was decoded at 0x4d004d: the same crash waiting to happen), and three that are not
  reachable code (after the CRT `exit()` call at 0x45382b and after RETs at 0x5f0043 and 0x7c07fc).
- Fix: `repair:0x13475e:0x134762` and `repair:0xd004c:0xd0051` in `tools/lift/export_exe.sh`. The later
  `vtables`/`immediates` passes leave 0x53475f alone (it is then inside an instruction of a function).
  `tools/lift/check_export.sh` runs the sweep, which fails on any hole that is not listed in its `KNOWN` table.

Hashes: old blocks_ir_sha256 88e6b06952c8198229151856fe1523f7fed3e58bc38fc409b26016943aa9a668 (1,293,770
instructions); new ae1291d3ebd88d7a3e8671656b2be41a1f9ea3ce266cd713f701b3e18b7ffb74 (1,293,770: the two stray
decodes gave way to the two real instructions). `sweep_fallthrough.py` on the new export: `FALLTHROUGH_HOLES unknown=0`.
