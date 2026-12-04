#pragma once
// Native code that does the whole work of a guest function (runtime/sacred/tile_row.c, native.c), each with its
// own run-time switch and a verify mode that compares it with the generated code in a forked process.
#include <cstdio>

struct X86;

namespace sacred {
class Control;

// A native replacement of a guest function: entered like the function (its return address at ESP), it returns 1
// having done the call, 0 having changed nothing (the caller runs the guest code), -1 when a non-local transfer left
// a guest call it made (pending; the call is not done).
using NativeWalk = int (*)(X86*);

// The functions, by number (sacred_native_call's `id`).
enum NativeFunction : int {
    native_tile_row = 0,   // 0x62ae90 cWorldView::renderTileRow, SACRED_TILE_ROW
    native_sprite_add = 1, // 0x628d50 the sprite batcher's quad add, SACRED_SPRITE_ADD
    native_count
};

// The guest function `id`, just entered by a CALL, run to its return: through `walk` unless switched off by its
// environment variable (unset or 1 on, 0 off; verify or verify:N: every Nth call, default 1, also runs the generated
// code in a forked child and compares registers, flags, the x87 status and every committed guest page outside the
// dead stack, reporting on stderr as <VARIABLE>_VERIFY, with the path counts the native code registered). False when
// a non-local transfer left it, as Control::run_call.
bool run_native(Control& control, int id, NativeWalk walk);
inline bool run_tile_row(Control& control, NativeWalk walk) {
    return run_native(control, native_tile_row, walk);
}
} // namespace sacred

extern "C" {
// The stand-in's way in: 0 when the function's switch is off (the caller runs the generated code), else 1 with the
// call done or left by a pending transfer.
int sacred_native_call(X86* c, int id, int (*walk)(X86*));
int sacred_tile_row_call(X86* c, int (*walk)(X86*));
// The switch of function `id`: 0 off, 1 on, 2 verify (read once). A stand-in called very often runs its native code
// itself while on and comes through sacred_native_call only to be verified.
int sacred_native_mode(int id);
// The native code's path counts, printed after every verify summary of function `id` (one line, no newline).
void sacred_native_paths(int id, void (*print)(FILE* out));
}
