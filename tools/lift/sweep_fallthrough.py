#!/usr/bin/env python3
"""Gate: every exported instruction that can fall through must fall through onto an exported instruction start.

When Ghidra decodes a stray start inside real code (typically a data dword that happens to point a byte into a CALL), it
never decodes the real instruction it overlaps: the listing then has a hole between the end of one instruction and the
stray start. The generated region leaves to the hole's address, which is not in the dispatch tables, and the game dies
with `missing compiled guest target ... not_admitted` when the code runs. The fix is a `repair:FIRST:LAST` spec in
tools/lift/export_exe.sh (clear the stray decode, disassemble at FIRST).

  sweep_fallthrough.py [--export DIR]   print every hole; exit 1 if one is not in KNOWN below
"""
import argparse
import gzip
import json
import sys

IMAGE_BASE = 0x400000
# Holes after code that never falls through, or after bytes that are not code (VA of the instruction -> reason).
KNOWN = {
    0x45382b: "CALL 0x84af7d is the CRT exit(); a jump table follows it at 0x453830",
    0x5f0045: "decoded from bytes after the RET at 0x5f0043 that nothing reaches",
    0x7c0802: "decoded from .text bytes after the RET 0xc at 0x7c07fc (code-pointer entry 0x3c0800)",
}


def holes(export):
    starts = set()
    falls = []
    with gzip.open(export + "/instructions.jsonl.gz", "rt") as stream:
        for line in stream:
            item = json.loads(line)
            rva = int(item["address"]["rva"], 16)
            starts.add(rva)
            fallthrough = item.get("fallthrough")
            if fallthrough and "rva" in fallthrough:
                falls.append((rva, item["mnemonic"], int(fallthrough["rva"], 16)))

    return [(rva, mnemonic, target) for rva, mnemonic, target in sorted(falls) if target not in starts]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--export", default="analysis/export/sacred-startup")
    args = parser.parse_args()
    unknown = 0
    for rva, mnemonic, target in holes(args.export):
        va = IMAGE_BASE + rva
        reason = KNOWN.get(va)
        unknown += reason is None
        print(f"{'known' if reason else 'HOLE'} {va:#x} {mnemonic} falls through to {IMAGE_BASE + target:#x}"
              f"{': ' + reason if reason else ''}")

    print(f"FALLTHROUGH_HOLES unknown={unknown}")
    return 1 if unknown else 0


if __name__ == "__main__":
    sys.exit(main())
