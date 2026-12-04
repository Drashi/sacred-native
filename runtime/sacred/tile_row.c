/* 0062ae90 cWorldView::renderTileRow(device, RowPos *row, detail), thiscall, ret 0xc, as native code.
 *
 * The walk over one row of tiles: for every tile the ground quad (or, while the ground mesh draws the ground, only a
 * water or lava quad) goes to the quad batcher and the water lists; the static objects of the tile chain, its dynamic
 * objects and the tile's sound source go to the view's draw lists. The translated function was the largest single
 * item of the game thread in town; here the walk and the hot helpers it calls run as C:
 * the record cache lookup (0x635e50 on a hit), the object table lookups (0x425ea0, 0x5fe000, 0x4280b0/d0/f0), the
 * sound check (0x425ec0 when it has nothing to play), the tile record lookup (0x416570), the singletons and _ftol.
 * Everything else (the quad batcher, the light of a quad, the vector growth, cache misses, the rare paths) is called
 * as guest code, with the arguments, the stack layout and the return addresses the original call sites give it.
 *
 * Contract (runtime/ddraw/ground_mesh.cpp, runtime/process/native_walk.cpp): sacred_tile_row_walk(c) is entered like
 * the function (ECX = the view, ESP at the return address) and either
 *   - returns 0 having changed nothing: the caller runs the generated code (the x87 state is not the in-game one,
 *     an input is outside the range below, the code is not the pinned one, a cell is missing);
 *   - returns 1 having done the whole call: registers, flags, x87 status, EIP and ESP after the RET 0xc and every
 *     store outside the dead stack as the generated code leaves them;
 *   - returns -1 when a non-local transfer left a guest call it made: the transfer is pending, the call is not done.
 * What it does not reproduce: the stores of its own frame and of the frames of the helpers it runs natively (dead
 * stack once the call returns, except where a local is passed by pointer: those are written), the x87 register
 * contents left behind in popped registers and the x87 instruction/data pointers.
 *
 * x87: the in-game state (PC 53, RC nearest, all masked, PE set, nothing pending, empty stack) is checked on entry;
 * the arithmetic is then IEEE double arithmetic as long as no result leaves the normal range, which bounds on the
 * floating-point inputs guarantee (see inputs_in_range). Each compare writes C3/C2/C0 (and clears C1) into the
 * status word where the original compares, each tile's last store writes C1, so the status word ends as the
 * original's. */
#include "x86.h"
#include "seh.h"
#include "runtime/modules/resolution_table.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The build also passes -ffp-contract=off; gcc does not know the standard pragma (-Werror=unknown-pragmas). */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

int sacred_ground_skip_build(uint32_t type);
int sacred_finish_call(X86* c, uint32_t slot);
void sacred_native_paths(int id, void (*print)(FILE* out));
void sacred_native_00629180(X86* c);
void sacred_native_006292c0(X86* c);

/* ---------------------------------------------------------------------------------------------- path counts */
/* How often each branch of the walk ran, rare ones and every hand-over to guest code included, so that a verify run
 * says what it covered (printed after each verify summary as SACRED_TILE_ROW_PATHS). */
#define TILE_ROW_PATHS(X)                                                                                              \
    X(walks), X(declined), X(tiles), X(quads), X(quad_night), X(water), X(kind_d), X(kind_d_skip), X(shore),           \
        X(shore_sound), X(effect), X(effect_grow), X(tile_record), X(chain_objects), X(chain_no_record),               \
        X(sound_check), X(sound_start), X(linked_400), X(linked_bit), X(linked_ring), X(dynamic), X(dynamic_water),    \
        X(dynamic_global), X(dynamic_ring), X(dynamic_type12), X(source), X(source_rect), X(source_push), X(end_bit),  \
        X(end_grow), X(push_grow), X(record_miss), X(object_repair), X(find_native), X(find_guest),                    \
        X(world_state_guest), X(flags_guest), X(mouse_guest), X(state_set)
#define PATH_ENUM(name) P_##name
#define PATH_NAME(name) #name
enum { TILE_ROW_PATHS(PATH_ENUM), P_COUNT };
static const char* const path_names[P_COUNT] = {TILE_ROW_PATHS(PATH_NAME)};
#undef PATH_ENUM
#undef PATH_NAME
static unsigned long paths[P_COUNT];
#define PATH(name) (++paths[P_##name])

static void print_paths(FILE* out) {
    for (int i = 0; i < P_COUNT; ++i) {
        fprintf(out, "%s%s=%lu", i ? " " : "", path_names[i], paths[i]);
    }
}

/* ------------------------------------------------------------------------------------------- pinned code, cells */
/* The bytes this file does the work of: the function and the parts of the callees run natively. */
static const struct {
    uint32_t address, length;
} pinned[] = {
    {0x0062ae90u, 0x2512u}, /* renderTileRow */
    {0x00635e50u, 0x48u},   /* render_record_cache_get_0x40 up to the hit return */
    {0x00640410u, 0x41u},   /* std::map<uint32_t, T>::find */
    {0x00425ea0u, 0x1cu},   /* object by id */
    {0x00425ec0u, 0x9bu},   /* sound of an object: up to the first call */
    {0x0042613bu, 0xcu},    /*   its "nothing" return */
    {0x0042617eu, 0xbu},    /*   and the early one */
    {0x004280b0u, 0x1au},   /* object type == 12 */
    {0x004280d0u, 0x13u},   /* object flag bit 2 */
    {0x004280f0u, 0x13u},   /* object flag bit 23 */
    {0x005fe000u, 0x53u},   /* cObjectManager::getData */
    {0x00416570u, 0x21u},   /* lowest set bit of a record's word +0xa */
    {0x006224b0u, 0x22u},   /* tile position constructor */
    {0x00417e70u, 0x6du},   /* worldState_instance */
    {0x00643110u, 0x32u},   /* renderFlags_instance */
    {0x00654f60u, 0x6cu},   /* getMouse */
    {0x00620090u, 0x33u},   /* cTileRenderer_instance */
    {0x00643430u, 0x32u},   /* render_state_cache_set */
    {0x0084a1f4u, 0x27u},   /* _ftol */
    {0x006354d0u, 0x1a9u},  /* find(position, 0) up to its bit 0 return */
    {0x006341f0u, 0x3eu},   /* sector holds position */
    {0x006342c0u, 0x71u},   /* sector of position */
    {0x00634340u, 0x3au},   /* sector by word: the resident test */
    {0x0063460bu, 0x1bu},   /*   and its returns */
    {0x0063ea70u, 0x1cu},   /* tile index in sector */
    {0x00622a40u, 0x31u},   /* sector bounds test */
};
#define PINNED_FNV 0x16d50d26u /* FNV-1a of the bytes above in this order; 0: report and accept (development) */

/* Resolution cells (tools/lift/resolution_sites.json) of the function's code sites. */
enum {
    CELL_W_F,       /* 0062b2ca f32 W */
    CELL_H50_F,     /* 0062b2f4 f32 H+50 */
    CELL_W2_F,      /* 0062b315 f32 W/2 */
    CELL_H2_F,      /* 0062b34e f32 H/2 */
    CELL_W2_I,      /* 0062b356 i32 W/2 */
    CELL_H2_I,      /* 0062b379 i32 H/2 */
    CELL_LIST_B,    /* 0062b472 disp of render list B (stride 0x90) */
    CELL_LIST_C,    /* 0062b486 disp of render list C (dwords) */
    CELL_LIST_BCAP, /* 0062b493 capacity of B/C */
    CELL_A0,        /* 0062b569 .. 0062b667: the fields of render list A (stride 0x98) */
    CELL_A1,
    CELL_A2,
    CELL_A3,
    CELL_A4,
    CELL_A5,
    CELL_A6,
    CELL_A7,
    CELL_A8,
    CELL_A9,
    CELL_CAMX,  /* 0062b94b i32 -(W/2) */
    CELL_CAMY,  /* 0062b951 i32 -(H/2) */
    CELL_DYN_X, /* 0062cad0 i32 W/2 */
    CELL_DYN_Y, /* 0062cae0 i32 H/2 */
    CELL_COUNT
};
static const uint32_t cell_sites[CELL_COUNT] = {
    0x0062b2cau, 0x0062b2f4u, 0x0062b315u, 0x0062b34eu, 0x0062b356u, 0x0062b379u, 0x0062b472u, 0x0062b486u,
    0x0062b493u, 0x0062b569u, 0x0062b57cu, 0x0062b599u, 0x0062b5c0u, 0x0062b5dbu, 0x0062b5f3u, 0x0062b607u,
    0x0062b627u, 0x0062b647u, 0x0062b667u, 0x0062b94bu, 0x0062b951u, 0x0062cad0u, 0x0062cae0u,
};
static uint32_t cells[CELL_COUNT];
static int ready = -1; /* -1 not checked yet, 0 the walk declines every call, 1 ready */

static int prepare(void) {
    uint32_t h = 0x811c9dc5u;
    for (size_t i = 0; i < sizeof pinned / sizeof pinned[0]; ++i) {
        for (uint32_t a = pinned[i].address; a < pinned[i].address + pinned[i].length; ++a) {
            h = (h ^ rd8(a)) * 0x01000193u;
        }
    }

    if (PINNED_FNV && h != PINNED_FNV) {
        fprintf(stderr, "SACRED_TILE_ROW the code differs from the pinned one (%08x): the walk stays off\n", h);
        return 0;
    }

    if (!PINNED_FNV) {
        fprintf(stderr, "SACRED_TILE_ROW pinned code fnv %08x\n", h);
    }

    sacred_native_paths(0, print_paths);
    for (int i = 0; i < CELL_COUNT; ++i) {
        unsigned lo = 0, hi = resolution_site_count;
        while (lo < hi) {
            const unsigned mid = (lo + hi) / 2;
            if (resolution_sites[mid].address < cell_sites[i]) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }

        if (lo == resolution_site_count || resolution_sites[lo].address != cell_sites[i]) {
            fprintf(stderr, "SACRED_TILE_ROW no resolution cell for %08x: the walk stays off\n", cell_sites[i]);
            return 0;
        }

        cells[i] = resolution_sites[lo].cell;
    }

    return 1;
}

/* ------------------------------------------------------------------------------------------------- helpers */
static float f32_of(uint32_t bits) {
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

static uint32_t bits_of(float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}

static double rdf(uint32_t a) {
    return f32_of(rd32(a));
}

static uint32_t cell(int i) {
    return rd32(cells[i]);
}

static double cellf(int i) {
    return f32_of(rd32(cells[i]));
}

/* _ftol: the value truncated to 64 bits, EAX the low half (an out-of-range value gives the integer indefinite). */
static uint32_t ftol(double v) {
    if (!(v >= -0x1p63 && v < 0x1p63)) {
        return 0;
    }

    return (uint32_t)(uint64_t)(int64_t)v;
}

static uint32_t ftol_high(double v) {
    if (!(v >= -0x1p63 && v < 0x1p63)) {
        return 0x80000000u;
    }

    return (uint32_t)((uint64_t)(int64_t)v >> 32);
}

/* FCOMP: C3 C2 C0 of ST0 against the operand, C1 clear. */
static void fcomp(X86* c, double a, double b) {
    uint16_t cc = 0;
    if (a != a || b != b) {
        cc = 0x4500u;
    } else if (a < b) {
        cc = 0x0100u;
    } else if (a == b) {
        cc = 0x4000u;
    }

    c->fpu_sw = (uint16_t)((c->fpu_sw & ~0x4700u) | cc);
}

/* FSTP m32 of a double: the single, and C1 = rounded up in magnitude. */
static float fstp32(X86* c, double v) {
    const float f = (float)v;
    c->fpu_sw = (uint16_t)((c->fpu_sw & ~0x0200u) | (fabs((double)f) > fabs(v) ? 0x0200u : 0u));
    return f;
}

/* A value the double arithmetic below keeps exact to the x87 one: zero, or normal with |v| in [2^-20, 2^24]. Sums,
 * differences and products of such values with the small integers of the tiles stay normal doubles, and their
 * stores to floats neither overflow nor underflow. */
static int tame(double v) {
    const double a = fabs(v);
    return v == 0 || (a >= 0x1p-20 && a <= 0x1p24);
}

/* ADD a, b: the flags. */
static void flags_add(X86* c, uint32_t a, uint32_t b) {
    const uint64_t wide = (uint64_t)a + b;
    const uint32_t r = (uint32_t)wide;
    c->eflags_cf = (uint32_t)(wide >> 32) & 1u;
    c->eflags_zf = r == 0;
    c->eflags_sf = r >> 31;
    c->eflags_of = (~(a ^ b) & (a ^ r)) >> 31;
    c->eflags_af = ((a ^ b ^ r) >> 4) & 1u;
    c->eflags_pf = parity8(r);
}

/* The call state of a walk. */
typedef struct Walk {
    X86* c;
    uint32_t view, frame;  /* EBP, F = ESP after the prologue */
    uint32_t world, view4; /* [[0xad5c40]] ([F+0x78]) and [view+4]: the two `this` of the world lookups */
    uint32_t ws;           /* the world state ([F+0x100]) */
} Walk;

/* A guest call as the CALL in front of `ret` makes it: the arguments are at sp (written by the caller), ECX =
 * `self`. 1 when the callee came back; 0 when a non-local transfer left it (pending). */
static int call_at(X86* c, uint32_t sp, uint32_t self, uint32_t target, uint32_t ret) {
    sp -= 4;
    wr32(sp, ret);
    c->r[R_ESP] = sp;
    c->r[R_ECX] = self;
    c->eip = target;
    if (RECOMP_DIRECT_OK(c)) {
        void (*f)(X86*) = recomp_direct_target(c, target);
        if (f) {
            RECOMP_DIRECT_CALL(c, f);
            if (RECOMP_DIRECT_BACK(c, ret)) {
                return 1;
            }

            if (*(const uint64_t*)((const char*)c + recomp_transfer_offset)) {
                return 0;
            }
        }
    }

    return sacred_finish_call(c, sp);
}

/* The quad batcher's stand-ins (native.c), which the original reaches by direct calls. */
static int call_native(X86* c, uint32_t sp, uint32_t self, void (*f)(X86*), uint32_t target, uint32_t ret) {
    sp -= 4;
    wr32(sp, ret);
    c->r[R_ESP] = sp;
    c->r[R_ECX] = self;
    c->eip = target;
    ++c->direct_depth;
    f(c);
    --c->direct_depth;
    if (RECOMP_DIRECT_BACK(c, ret)) {
        return 1;
    }

    if (*(const uint64_t*)((const char*)c + recomp_transfer_offset)) {
        return 0;
    }

    return sacred_finish_call(c, sp);
}

/* Arguments: n dwords pushed last-first, so args[0] is the first (lowest) one; ESP was `base` before the pushes. */
static uint32_t args_at(uint32_t base, const uint32_t* args, unsigned n) {
    const uint32_t sp = base - 4u * n;
    for (unsigned i = 0; i < n; ++i) {
        wr32(sp + 4u * i, args[i]);
    }

    return sp;
}

#define GUEST(w, base, self, target, ret, ...)                                                                         \
    do {                                                                                                               \
        const uint32_t args_[] = {__VA_ARGS__};                                                                        \
        if (!call_at((w)->c, args_at((base), args_, sizeof args_ / sizeof args_[0]), (self), (target), (ret))) {       \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)
#define GUEST0(w, base, self, target, ret)                                                                             \
    do {                                                                                                               \
        if (!call_at((w)->c, (base), (self), (target), (ret))) {                                                       \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)
#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if ((expr) < 0) {                                                                                              \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)

/* 0x417e70 worldState_instance (SEH frame, creates it on first use): EAX the instance, ECX the SEH head. */
static int world_state(Walk* w, uint32_t sp, uint32_t ret, uint32_t* out) {
    X86* c = w->c;
    const uint32_t instance = rd32(0x00aa4544u);
    if (instance) {
        c->r[R_EAX] = instance;
        c->r[R_ECX] = rd32(c->fs_base);
        *out = instance;
        return 1;
    }

    PATH(world_state_guest);
    GUEST0(w, sp, c->r[R_ECX], 0x00417e70u, ret);
    *out = c->r[R_EAX];
    return 1;
}

/* 0x635e50 the record of a render list id through the record cache of `self` (a std::map at +0xde50 whose nodes
 * keep a use stamp at +0x54): native on a hit, the guest function on a miss (it reads the record from the file). */
static int record(Walk* w, uint32_t sp, uint32_t self, uint32_t key, uint32_t ret, uint32_t* out) {
    if (key) {
        const uint32_t head = rd32(self + 0xde50u);
        uint32_t node = rd32(head + 4), best = head;
        while (node) {
            if (rd32(node + 0x10) < key) {
                node = rd32(node + 0xc);
            } else {
                best = node;
                node = rd32(node + 8);
            }
        }

        if (best != head && key >= rd32(best + 0x10)) {
            wr32(best + 0x54, rd32(0x00cd7a50u));
            *out = best + 0x14;
            w->c->budget += 40;
            return 1;
        }
    }

    PATH(record_miss);
    GUEST(w, sp, self, 0x00635e50u, ret, key);
    *out = w->c->r[R_EAX];
    return 1;
}

/* 0x5fe000 cObjectManager::getData(id): the object, the guest function when the table entry needs its repair log. */
static int object_data(Walk* w, uint32_t sp, uint32_t id, uint32_t ret, uint32_t* out) {
    const uint32_t manager = rd32(0x00ad5c40u);
    if (!id) {
        *out = 0;
        return 1;
    }

    const uint32_t begin = rd32(manager + 4), count = (uint32_t)((int32_t)(rd32(manager + 8) - begin) >> 2);
    if (id >= count) {
        *out = 0;
        return 1;
    }

    const uint32_t object = rd32(begin + id * 4);
    if (!object) {
        *out = 0;
        return 1;
    }

    if (rd32(object + 0xc) == id) {
        *out = object;
        return 1;
    }

    PATH(object_repair);
    GUEST(w, sp, manager, 0x005fe000u, ret, id);
    *out = w->c->r[R_EAX];
    return 1;
}

/* 0x4280b0, 0x4280d0, 0x4280f0 on the type table [0xaab5e4] (128-byte rows). */
static int type_is_12(uint32_t type) {
    return rd8(type * 128 + rd32(0x00aab5e4u) + 0x2e) == 0xc;
}

static int type_bit(uint32_t type, unsigned bit) {
    return (rd32(type * 128 + rd32(0x00aab5e4u)) >> bit) & 1u;
}

/* 0x416570: the index of the lowest set bit of the word at +0xa, 0 for none. */
static uint32_t lowest_bit(uint32_t record) {
    const uint32_t word = rd16(record + 0xa);
    for (uint32_t i = 0; i < 16; ++i) {
        if (word & (1u << i)) {
            return i;
        }
    }

    return 0;
}

/* 0x6342c0 the sector of a tile position (x, y at +4, +8) from the 128 x 128 word map at view + 0x284, 0 outside it;
 * the caller writes it to the position's word. */
static uint32_t sector_of(uint32_t view, uint32_t x, uint32_t y) {
    const uint32_t sy = (uint32_t)((int32_t)(y + ((uint32_t)((int32_t)y >> 31) & 0x3f)) >> 6);
    const uint32_t sx = (uint32_t)((int32_t)(x + ((uint32_t)((int32_t)x >> 31) & 0x3f)) >> 6);
    if ((uint16_t)sy >= 0x80 || (uint16_t)sx >= 0x80 || (int32_t)y < 0 || (int32_t)x < 0) {
        return 0;
    }

    return rd16(view + 0x284 + ((((sy & 0xffff) << 7) + (sx & 0xffff)) << 1));
}

/* 0x6341f0 whether the sector `word` (a table entry of view + 0x240) holds x, y (0x622a40: its 64 x 64 tiles from
 * +0x44, +0x48). */
static int sector_holds(uint32_t view, uint32_t word, uint32_t x, uint32_t y) {
    const uint32_t table = rd32(view + 0x240);
    if (!word || word >= (uint32_t)((int32_t)(rd32(view + 0x244) - table) >> 2) || !rd32(table + word * 4)) {
        return 0;
    }

    const uint32_t sector = rd32(table + word * 4);
    const int32_t x0 = (int32_t)rd32(sector + 0x44), y0 = (int32_t)rd32(sector + 0x48);
    return (int32_t)x >= x0 && (int32_t)x < x0 + 0x40 && (int32_t)y >= y0 && (int32_t)y < y0 + 0x40;
}

/* 0x634340 the sector of `word` when it is resident (flag 0x10000 at +0x30); 0 when the guest function has work to
 * do (loading it, evicting others) or would return 0. */
static uint32_t resident_sector(uint32_t view, uint32_t word) {
    if (word >= rd32(view + 0x8284)) {
        return 0;
    }

    const uint32_t sector = rd32(rd32(view + 0x240) + word * 4);
    return sector && (rd32(sector + 0x30) & 0x10000) ? sector : 0;
}

/* 0x6354d0 the render list id of the record at a tile position with flag 0x10 (find(position, 0)), as the walk asks
 * for a tile's record: the position's sector (0x6342c0 unless its word names one that holds it), the tile there,
 * shifted by the tile's own offsets (+0x1c, +0x1d), then the tile at the shifted position, and along its record
 * chain (+4, then +0x1f) the first record with flag 0x10 in byte +8. Native while both sectors are resident; else,
 * before it has written anything, the guest function. */
static int find_record(Walk* w, uint32_t sp, uint32_t view, uint32_t pos, uint32_t ret, uint32_t* out) {
    X86* c = w->c;
    const uint32_t word = rd16(pos), x = rd32(pos + 4), y = rd32(pos + 8);
    uint32_t first = word;
    int compute = 0;
    if (word ? !sector_holds(view, word, x, y) : !((int32_t)x < 0 && (int32_t)y < 0)) {
        first = sector_of(view, x, y);
        compute = 1;
    }

    uint32_t x2 = x, y2 = y, second = word, sector = 0;
    if (first) {
        const uint32_t s1 = resident_sector(view, first);
        if (!s1) {
            goto guest;
        }

        uint16_t cx = (uint16_t)((uint16_t)rd32(s1 + 0x48) * 0x3ffu + (uint16_t)y);
        cx = (uint16_t)((uint16_t)(cx << 6) - (uint16_t)rd32(s1 + 0x44) + (uint16_t)x);
        const uint32_t tile = ((uint32_t)cx << 5) + rd32(s1 + 0x6c);
        if (tile) {
            x2 = x + (uint32_t)(int32_t)(int8_t)rd8(tile + 0x1c);
            y2 = y + (uint32_t)(int32_t)(int8_t)rd8(tile + 0x1d);
        }
    }

    if (word ? !sector_holds(view, word, x2, y2) : !((int32_t)x2 < 0 && (int32_t)y2 < 0)) {
        second = sector_of(view, x2, y2);
    }

    if (second) {
        sector = resident_sector(view, second);
        if (!sector) {
            goto guest;
        }
    }

    PATH(find_native);
    if (compute) {
        wr16(pos, (uint16_t)first);
    }

    c->budget += 60;
    *out = 0;
    if (!second) {
        return 1;
    }

    const uint32_t index = ((y2 - rd32(sector + 0x48)) << 6) - rd32(sector + 0x44) + x2;
    const uint32_t tile = ((index & 0xffff) << 5) + rd32(sector + 0x6c);
    if (!tile || !(rd8(tile + 0x1e) & 1)) {
        return 1;
    }

    for (uint32_t key = rd32(tile + 4); key;) {
        uint32_t rec;
        CHECK(record(w, sp, view, key, 0x00635642u, &rec));
        if (!rec) {
            return 1;
        }

        if (rd8(rec + 8) & 0x10) {
            *out = key;
            return 1;
        }

        key = rd32(rec + 0x1f);
    }

    return 1;

guest:
    PATH(find_guest);
    GUEST(w, sp, view, 0x006354d0u, ret, pos, 0);
    *out = c->r[R_EAX];
    return 1;
}

/* 0x6224b0 the tile position {word sector, x, y, byte} at `at`. */
static void tile_position(uint32_t at, uint32_t sector, uint32_t x, uint32_t y, uint32_t byte) {
    wr16(at, (uint16_t)sector);
    wr32(at + 4, x);
    wr32(at + 8, y);
    wr8(at + 0xc, (uint8_t)byte);
}

/* push_back of a 24-byte draw entry onto the vector {begin, end, cap} at `vector`; when it is full, the growth call
 * 0x632c80(end, &entry, &allocator, 1, 1) with the entry in the frame at F + slot and the allocator byte at
 * F + byte, as the call site lays them out. */
static int push_entry(Walk* w, uint32_t vector, const uint32_t entry[6], uint32_t slot, uint32_t byte, uint32_t ret) {
    const uint32_t end = rd32(vector + 4);
    if (end != rd32(vector + 8)) {
        if (end) {
            for (int i = 0; i < 6; ++i) {
                wr32(end + 4u * i, entry[i]);
            }
        }

        wr32(vector + 4, end + 0x18);
        return 1;
    }

    PATH(push_grow);
    for (int i = 0; i < 6; ++i) {
        wr32(w->frame + slot + 4u * i, entry[i]);
    }

    GUEST(w, w->frame, vector, 0x00632c80u, ret, end, w->frame + slot, w->frame + byte, 1, 1);
    return 1;
}

/* An entry {kind, id, (float)dx, (float)dy, ftol(x), ftol(y)}. */
static void entry_of(uint32_t entry[6], uint32_t kind, uint32_t id, int32_t dx, int32_t dy, uint32_t xi, uint32_t yi) {
    entry[0] = kind;
    entry[1] = id;
    entry[2] = bits_of((float)dx);
    entry[3] = bits_of((float)dy);
    entry[4] = xi;
    entry[5] = yi;
}

/* The tile state of one iteration of the tile loop (the frame locals of the original). */
typedef struct Tile {
    uint32_t sector_slot; /* [F+0x18] view + 0x970b0 + 4 * sector */
    uint32_t sector;      /* [F+0x44] after the quad part */
    int32_t index;        /* [F+0x30] the tile index in the sector */
    uint32_t tile;        /* [F+0x60] the tile record (32 bytes) */
    uint32_t chain;       /* [F+0x5c] its object chain */
    uint32_t dynamic;     /* [F+0x70] its dynamic object list */
    uint32_t layer;       /* [F+0x2c] */
    uint32_t flags;       /* [F+0x90] byte +0x1e */
    int32_t shift_x;      /* [F+0x38] (int8) +0x1c */
    uint32_t type;        /* [F+0x64] byte +0x1f */
    int32_t shift_y;      /* [F+0xb0] (int8) +0x1d */
    int water;            /* [F+0x27] */
    uint32_t xi, yi;      /* ftol of the row position x (this tile) and y */
    uint16_t sector_word; /* [F+0x34] */
} Tile;

/* ------------------------------------------------------------------------------------- the ground quad, water */
/* 0062b103..0062b7ff for a tile that keeps its quad build. */
static int ground_quad(Walk* w, Tile* t, double x, double y, uint32_t device, int night, uint32_t* texture) {
    X86* c = w->c;
    const uint32_t V = w->view, F = w->frame, tile = t->tile;
    const double zoom = rdf(V + 0xb60);
    const double inv = rdf(0x0089066cu) / zoom;
    const uint32_t def = rd32(rd32(V + 4) + 0x258) + (rd32(tile) << 6);
    const uint32_t uv = V + 32u * rd16(def + 0x24);
    const float sx = (float)(inv * x), sy = (float)(inv * y);
    const float q0x = (float)((double)sx + rdf(V + 0xa70)), q0y = (float)((double)sy + rdf(V + 0xa74));
    wr32(V + 0xad0, bits_of(q0x));
    wr32(V + 0xad4, bits_of(q0y));
    wr32(V + 0xae4, rd32(uv + 0x830));
    wr32(V + 0xae8, rd32(uv + 0x834));
    const float q1x = (float)((double)sx + rdf(V + 0xa78)), q1y = (float)((double)sy + rdf(V + 0xa7c));
    wr32(V + 0xaf4, bits_of(q1x));
    wr32(V + 0xaf8, bits_of(q1y));
    wr32(V + 0xb08, rd32(uv + 0x838));
    wr32(V + 0xb0c, rd32(uv + 0x83c));
    const float q2x = (float)((double)sx + rdf(V + 0xa80)), q2y = (float)((double)sy + rdf(V + 0xa84));
    wr32(V + 0xb18, bits_of(q2x));
    wr32(V + 0xb1c, bits_of(q2y));
    const double q3x = (double)sx + rdf(V + 0xa88), q3y = (double)sy + rdf(V + 0xa8c);
    wr32(V + 0xb2c, rd32(uv + 0x840));
    wr32(V + 0xb30, rd32(uv + 0x844));
    wr32(V + 0xb3c, bits_of((float)q3x));
    wr32(V + 0xb40, bits_of((float)q3y));
    wr32(V + 0xb50, rd32(uv + 0x848));
    wr32(V + 0xb54, rd32(uv + 0x84c));
    /* The corner heights: y -= height * (1 / zoom). */
    const double h0 = (int8_t)rd8(tile + 0x10), h1 = (int8_t)rd8(tile + 0x11), h2 = (int8_t)rd8(tile + 0x12),
                 h3 = (int8_t)rd8(tile + 0x13);
    wr32(V + 0xad4, bits_of((float)((double)q0y - h0 * inv)));
    const float q1y_ = (float)((double)q1y - h1 * inv);
    wr32(V + 0xaf8, bits_of(q1y_));
    const float q2y_ = (float)((double)q2y - h3 * inv);
    wr32(V + 0xb1c, bits_of(q2y_));
    wr32(V + 0xb40, bits_of(fstp32(c, q3y - h2 * inv)));
    /* On screen? */
    fcomp(c, q3x, rdf(0x00890668u));
    if (!(q3x > rdf(0x00890668u))) {
        return 1;
    }

    fcomp(c, q0x, cellf(CELL_W_F));
    if (q0x >= cellf(CELL_W_F)) {
        return 1;
    }

    fcomp(c, q2y_, rdf(0x00892120u));
    if (!(q2y_ > rdf(0x00892120u))) {
        return 1;
    }

    fcomp(c, q1y_, cellf(CELL_H50_F));
    if (q1y_ >= cellf(CELL_H50_F)) {
        return 1;
    }

    PATH(quads);
    const uint32_t c14 = rd8(tile + 0x14), c15 = rd8(tile + 0x15), c16 = rd8(tile + 0x16), c17 = rd8(tile + 0x17);
    if (night) {
        PATH(quad_night);
        const uint32_t xi = ftol(((double)sx - cellf(CELL_W2_F)) * zoom) + cell(CELL_W2_I);
        const uint32_t yi = ftol(((double)sy - cellf(CELL_H2_F)) * zoom) + cell(CELL_H2_I);
        uint32_t renderer = 0x00ad7740u;
        const uint32_t sp = F - 0x20;
        const uint32_t args[] = {V + 0xad0, V + 0xab0, xi, yi, c14, c15, c17, c16};
        args_at(F, args, 8);
        if (!(rd8(0x00ad7780u) & 1)) {
            GUEST0(w, sp, c->r[R_ECX], 0x00620090u, 0x0062b38fu);
            renderer = c->r[R_EAX];
        }

        GUEST0(w, sp, renderer, 0x0061ed70u, 0x0062b396u);
    } else {
        wr32(V + 0xae0, c14 * 0x10101u | 0xff000000u);
        wr32(V + 0xb04, c15 * 0x10101u | 0xff000000u);
        wr32(V + 0xb28, c17 * 0x10101u | 0xff000000u);
        wr32(V + 0xb4c, c16 * 0x10101u | 0xff000000u);
    }

    const uint32_t handle = rd32(def + 0x20);
    if (*texture != handle) {
        *texture = handle;
        const uint32_t args[] = {device, handle};
        if (!call_native(c, args_at(F, args, 2), V + 0x86890, sacred_native_006292c0, 0x006292c0u, 0x0062b439u)) {
            return -1;
        }
    }

    {
        const uint32_t args[] = {device, V + 0xad0};
        if (!call_native(c, args_at(F, args, 2), V + 0x86890, sacred_native_00629180, 0x00629180u, 0x0062b44du)) {
            return -1;
        }
    }

    wr32(V + 0x97078, rd32(V + 0x97078) + 1);
    if (t->layer) {
        const uint32_t n = rd32(V + 0x3ff1c);
        const uint32_t dst = V + n * 0x90 + cell(CELL_LIST_B);
        for (uint32_t i = 0; i < 0x24; ++i) {
            wr32(dst + 4 * i, rd32(V + 0xad0 + 4 * i));
        }

        wr32(V + rd32(V + 0x3ff1c) * 4 + cell(CELL_LIST_C), t->layer);
        const uint32_t m = rd32(V + 0x3ff1c);
        if ((int32_t)m < (int32_t)cell(CELL_LIST_BCAP)) {
            wr32(V + 0x3ff1c, m + 1);
        }
    }

    const uint32_t group = t->type & 0xf0;
    if (group != 0x90 && group != 0xa0) {
        return 1;
    }

    t->water = 1;
    PATH(water);
    const uint32_t info = rd32(rd32(t->sector_slot) + 0x17c);
    const uint32_t kind = group == 0x90 ? rd8(info + 0xf7) : rd8(info + 0xf8);
    if (kind == 0xd) {
        PATH(kind_d);
        tile_position(F + 0x3ec, 0, 0xdeb, 0x538, 0);
        GUEST(w, F, w->world, 0x006354d0u, 0x0062b525u, F + 0x3ec, 0);
        const uint32_t found = c->r[R_EAX];
        if (found) {
            uint32_t rec;
            CHECK(record(w, F, w->world, found, 0x0062b531u, &rec));
            if (rec) {
                GUEST(w, F, w->world, 0x00634150u, 0x0062b540u, rd32(rec + 0x27));
                const uint32_t r = c->r[R_EAX];
                if (r && rd16(r + 0xa) == 2) {
                    PATH(kind_d_skip);
                    t->water = 0;
                    return 1;
                }
            }
        }
    }

    /* Render list A. */
    const uint32_t n = rd32(V + 0x80e3c), at = V + n * 0x98;
    const int32_t quotient = t->index / 64, remainder = t->index % 64;
    wr32(at + cell(CELL_A0), tile);
    wr32(at + cell(CELL_A1), bits_of(sx));
    wr32(at + cell(CELL_A2), bits_of(sy));
    wr32(at + cell(CELL_A3), (uint32_t)remainder);
    wr32(at + cell(CELL_A4), (uint32_t)quotient);
    wr16(at + cell(CELL_A5), t->sector_word);
    for (uint32_t i = 0; i < 8; ++i) {
        wr32(at + cell(CELL_A6) + 4 * i, rd32(V + 0xad0 + 4 * i));
    }

    for (uint32_t i = 0; i < 8; ++i) {
        wr32(at + cell(CELL_A7) + 4 * i, rd32(V + 0xaf4 + 4 * i));
    }

    for (uint32_t i = 0; i < 8; ++i) {
        wr32(at + cell(CELL_A8) + 4 * i, rd32(V + 0xb18 + 4 * i));
    }

    for (uint32_t i = 0; i < 8; ++i) {
        wr32(at + cell(CELL_A9) + 4 * i, rd32(V + 0xb3c + 4 * i));
    }

    wr32(V + 0x80e3c, n + 1);
    if (kind < 4 || kind > 6) {
        return 1;
    }

    /* A shore tile (kinds 4..6) whose neighbours are all water: its sound source. */
    PATH(shore);
    const uint32_t sector = rd32(t->sector_slot);
    tile_position(F + 0xf0, rd32(sector + 0x28), rd32(sector + 0x44) + (uint32_t)remainder,
                  rd32(sector + 0x48) + (uint32_t)quotient, 0);
    GUEST(w, F, w->world, 0x00634af0u, 0x0062b6ceu, F + 0xf0);
    const uint32_t here = c->r[R_EAX];
    if (!here || (int8_t)rd8(here + 0x10) > -2 || (int8_t)rd8(here + 0x11) > -2 || (int8_t)rd8(here + 0x12) > -2 ||
        (int8_t)rd8(here + 0x13) > -2) {
        return 1;
    }

    for (int32_t i = -1; i < 2; ++i) {
        for (int32_t j = -1; j < 2; ++j) {
            wr32(F + 0x11c, rd32(F + 0xf0));
            wr32(F + 0x120, rd32(F + 0xf4) + (uint32_t)i);
            wr32(F + 0x124, rd32(F + 0xf8) + (uint32_t)j);
            wr32(F + 0x128, rd32(F + 0xfc));
            GUEST(w, F, w->world, 0x00634af0u, 0x0062b75au, F + 0x11c);
            const uint32_t near = c->r[R_EAX];
            if (near) {
                const uint32_t g = rd8(near + 0x1f) & 0xf0;
                if (g != 0x90 && g != 0xa0) {
                    return 1;
                }
            }
        }
    }

    PATH(shore_sound);
    wr16(F + 0x3ac, rd16(F + 0xf0));
    const double scale_add = rdf(0x00890670u), scale = rdf(0x008920e4u);
    const uint32_t sx_ = ftol(((double)(int32_t)rd32(F + 0xf4) + scale_add) * scale);
    const uint32_t sy_ = ftol(((double)(int32_t)rd32(F + 0xf8) + scale_add) * scale);
    wr8(F + 0x3b8, rd8(F + 0xfc));
    const uint32_t args[] = {rd32(F + 0x3ac), sx_, sy_, rd32(F + 0x3b8)};
    GUEST0(w, args_at(F, args, 4), w->ws, 0x0041af60u, 0x0062b7ffu);
    return 1;
}

/* 0062b7ff: a tile with flag 0x10 of a ground group (1, 2, water, lava) adds its position to the vector at
 * view + 0x86884 (16-byte entries, 0x4221c0 grows it). */
static int tile_effect(Walk* w, Tile* t) {
    const uint32_t V = w->view, F = w->frame;
    if ((t->flags & 0x10) && ((t->type & 0xf0) == 0x10 || (t->type & 0xf0) == 0x20 || (t->type & 0xf0) == 0x90 ||
                              (t->type & 0xf0) == 0xa0)) {
        PATH(effect);
        const uint32_t sec = rd32(t->sector_slot);
        tile_position(F + 0x10c, rd32(sec + 0x28), rd32(sec + 0x44) + (uint32_t)(t->index % 64),
                      rd32(sec + 0x48) + (uint32_t)(t->index / 64), 0);
        const uint32_t end = rd32(V + 0x86888);
        if (end != rd32(V + 0x8688c)) {
            if (end) {
                for (uint32_t i = 0; i < 4; ++i) {
                    wr32(end + 4 * i, rd32(F + 0x10c + 4 * i));
                }
            }

            wr32(V + 0x86888, end + 0x10);
        } else {
            PATH(effect_grow);
            GUEST(w, F, V + 0x86884, 0x004221c0u, 0x0062b8d7u, end, F + 0x10c, F + 0x82, 1, 1);
        }
    }

    return 1;
}

/* -------------------------------------------------------------------------------------------- the object chain */
/* The record of the tile's flag-1 object, [F+0x1c]: an object of the chain whose record type differs is skipped. */
static int other_type(Walk* w, uint32_t tile_record, uint32_t rec) {
    if (!tile_record) {
        return 0;
    }

    const uint32_t types = rd32(w->view4 + 0x268);
    return rd16(rec + 0x2b) != rd16((rd32(tile_record + 0x27) << 4) + types + 0xa);
}

static int object_chain(Walk* w, Tile* t, uint32_t tile_record) {
    X86* c = w->c;
    const uint32_t V = w->view;
    const uint32_t cam_x = rd32(0x00ad7998u) + cell(CELL_CAMX), cam_y = rd32(0x00ad799cu) + cell(CELL_CAMY);
    uint32_t id = t->chain;
    while (id) {
        recomp_tick(c, 40);
        uint32_t rec;
        CHECK(record(w, w->frame, w->view4, id, 0x0062b972u, &rec));
        PATH(chain_objects);
        if (!rec) {
            PATH(chain_no_record);
            GUEST(w, w->frame, c->r[R_ECX], 0x0066ef40u, 0x0062c25eu, 0x0095fc9cu, id);
            return 1;
        }

        const uint32_t rflags = rd32(rec + 8);
        if (!(rflags & 0x290)) {
            const int32_t dx = (int32_t)(rd32(rec + 0xe) - cam_x), dy = (int32_t)(rd32(rec + 0x12) - cam_y);
            const uint32_t types = rd32(0x00aab5e4u), object_id = rd32(rec + 4);
            const uint32_t object = (int32_t)object_id > 0 && (int32_t)object_id < 0x7e60 ? object_id * 128 + types : 0;
            if (object) {
                /* 0x425ec0(id, 0, 0): a sound to start; native while it has none. */
                int sound = 1;
                if ((int32_t)object_id <= 0 || (int32_t)object_id >= 0x7e60) {
                    sound = 0;
                } else if (!rd32(object + 0x24)) {
                    const uint32_t row = rd16(object + 0x18), table = rd32(types + 0x563004);
                    sound = object_id < 0x1fff && (int32_t)row < (int32_t)rd32(types + 0x563000) && table &&
                            table + row * 258 && rd32(table + row * 258 + 0x80) == object_id;
                }

                if (sound) {
                    PATH(sound_check);
                    GUEST(w, w->frame, types, 0x00425ec0u, 0x0062b9dau, object_id, 0, 0);
                    if (c->r[R_EAX]) {
                        PATH(sound_start);
                        GUEST0(w,
                               args_at(w->frame,
                                       (const uint32_t[]){0xd, 0, id, rd32(rec + 0xe), rd32(rec + 0x12), rd32(rec + 4),
                                                          0, 0, 0, 0},
                                       10),
                               c->r[R_ECX], 0x006770e0u, 0x0062b9fcu);
                        GUEST0(w, w->frame - 40, c->r[R_EAX], 0x0067a7a0u, 0x0062ba03u);
                    }
                }

                uint32_t entry[6];
                if ((rd32(object) & 0x10000) && !(rd32(rec + 8) & 0x800) && rd16(rec + 0x2b) == 1 &&
                    rd8(0x0182ee78u) >= 1) {
                    entry_of(entry, 8, id, dx, dy, t->xi, t->yi);
                    CHECK(push_entry(w, V + 0x96adc, entry, 0x18c, 0x83, 0x0062bace));
                }

                const uint32_t oflags = rd32(object);
                if (oflags & 4) {
                    if (!other_type(w, tile_record, rec)) {
                        if (rd8(rec + 8) & 0x20) {
                            entry_of(entry, 2, id, dx, dy, t->xi, t->yi);
                            if (t->water) {
                                CHECK(push_entry(w, 0x00ad7848u, entry, 0x2ac, 0xad, 0x0062c246u));
                            } else {
                                CHECK(push_entry(w, V + 0x96ad0, entry, 0x1bc, 0x85, 0x0062c246u));
                            }
                        } else if (rd16(rec + 0x2b) == 1) {
                            entry_of(entry, 1, id, dx, dy, t->xi, t->yi);
                            CHECK(push_entry(w, V + 0x96ad0, entry, 0x33c, 0x9b, 0x0062c246u));
                        } else {
                            entry_of(entry, 1, id, dx, dy, t->xi, t->yi);
                            CHECK(push_entry(w, V + 0x96ae8, entry, 0x1ec, 0x87, 0x0062c246u));
                        }
                    }
                } else if (oflags & 0x800000) {
                    if (!other_type(w, tile_record, rec)) {
                        if (rd8(rec + 8) & 0x20) {
                            entry_of(entry, 2, id, dx, dy, t->xi, t->yi);
                            CHECK(push_entry(w, V + 0x96b00, entry, 0x2dc, 0xa7, 0x0062c246u));
                        } else {
                            entry_of(entry, 1, id, dx, dy, t->xi, t->yi);
                            CHECK(push_entry(w, V + 0x96b00, entry, 0x21c, 0x8d, 0x0062c246u));
                        }
                    }
                } else {
                    const uint32_t f = rd32(rec + 8);
                    if (f & 8) {
                        if (!other_type(w, tile_record, rec)) {
                            if (f & 0x20) {
                                entry_of(entry, 2, id, dx, dy, t->xi, t->yi);
                                CHECK(push_entry(w, V + 0x96af4, entry, 0x30c, 0xa3, 0x0062c246u));
                            } else if (rd8(0x0182ee78u) >= 1 && (oflags & 0x10000) && !(f & 0x800) &&
                                       rd16(rec + 0x2b) > 1) {
                                entry_of(entry, 0x11, id, dx, dy, t->xi, t->yi);
                                CHECK(push_entry(w, V + 0x96af4, entry, 0x24c, 0x8f, 0x0062c246u));
                            } else {
                                entry_of(entry, 1, id, dx, dy, t->xi, t->yi);
                                CHECK(push_entry(w, V + 0x96af4, entry, 0x12c, 0xaf, 0x0062c246u));
                            }
                        }
                    } else if (f & 0x20) {
                        entry_of(entry, 2, id, dx, dy, t->xi, t->yi);
                        CHECK(push_entry(w, V + 0x96af4, entry, 0x27c, 0x95, 0x0062c246u));
                    } else {
                        entry_of(entry, 1, id, dx, dy, t->xi, t->yi);
                        CHECK(push_entry(w, V + 0x96af4, entry, 0x15c, 0x96, 0x0062c246u));
                    }
                }
            }
        }

        id = rd32(rec + 0x1f);
    }

    return 1;
}

/* An entry {0, id, 0, 0, ftol(x), ftol(y)} of a linked object, to one of three lists by its type. */
static int linked_entry(Walk* w, Tile* t, uint32_t id, uint32_t object, int check_24, const uint32_t slots[6],
                        uint32_t ret) {
    const uint32_t V = w->view, type = rd32(object + 0x10);
    const uint32_t entry[6] = {0, id, 0, 0, t->xi, t->yi};
    if (type_bit(type, 23)) {
        return push_entry(w, V + 0x96b00, entry, slots[0], slots[1], ret);
    }

    if (type_bit(type, 2) && (!check_24 || !rd8(object + 0x24))) {
        return push_entry(w, V + 0x96ad0, entry, slots[2], slots[3], ret);
    }

    return push_entry(w, V + 0x96af4, entry, slots[4], slots[5], ret);
}

/* 0062c298: the objects linked to the tile's flag-1 object (rare). */
static int linked_objects(Walk* w, Tile* t, uint32_t tile_record) {
    X86* c = w->c;
    const uint32_t V = w->view, F = w->frame;
    const uint32_t sector = rd32(t->sector_slot);
    const uint32_t quotient = (uint32_t)(t->index / 64), remainder = (uint32_t)(t->index % 64);
    if (rd32(tile_record + 8) & 0x400) {
        PATH(linked_400);
        tile_position(F + 0x3bc, 0, rd32(sector + 0x44) + remainder, rd32(sector + 0x48) + quotient, 0);
        uint32_t key = rd32(tile_record + 0x17);
        while (key) {
            GUEST(w, F, w->view4, 0x00634c50u, 0x0062c306u, F + 0x3bc, key);
            const uint32_t links = c->r[R_EAX];
            for (uint32_t id = rd32(links + 8); id;) {
                uint32_t object;
                CHECK(object_data(w, F, id, 0x0062c323u, &object));
                if (!object) {
                    GUEST(w, F, c->r[R_ECX], 0x0066ef40u, 0x0062c3f5u, 0x0095d128u);
                    break;
                }

                if (!type_is_12(rd32(object + 0x10))) {
                    const uint32_t entry[6] = {0, id, 0, 0, t->xi, t->yi};
                    CHECK(push_entry(w, V + 0x96af4, entry, 0x144, 0x98, 0x0062c3d8u));
                }

                id = rd32(object + 0x30);
            }

            for (uint32_t id = rd32(links + 8); id;) {
                uint32_t object;
                CHECK(object_data(w, F, id, 0x0062c413u, &object));
                if (!object) {
                    GUEST(w, F, c->r[R_ECX], 0x0066ef40u, 0x0062c630u, 0x0095d128u);
                    break;
                }

                if (type_is_12(rd32(object + 0x10))) {
                    static const uint32_t slots[6] = {0x174, 0xa5, 0x1a4, 0x81, 0x1d4, 0x80};
                    CHECK(linked_entry(w, t, id, object, 1, slots, 0x0062c618u));
                }

                id = rd32(object + 0x30);
            }

            uint32_t rec;
            CHECK(record(w, F, w->view4, key, 0x0062c640u, &rec));
            key = rd32(rec + 0x1f);
        }

        return 1;
    }

    PATH(linked_bit);
    tile_position(F + 0x39c, 0, rd32(sector + 0x44) + remainder, rd32(sector + 0x48) + quotient, 0);
    tile_position(F + 0x3cc, 0, rd32(F + 0x3a0) + (uint32_t)t->shift_x, rd32(F + 0x3a4) + (uint32_t)t->shift_y, 0);
    const uint32_t bit = lowest_bit((rd32(tile_record + 0x27) << 4) + rd32(w->view4 + 0x268));
    GUEST(w, F, w->view4, 0x006354d0u, 0x0062c6e4u, F + 0x3cc, bit);
    const uint32_t found = c->r[R_EAX];
    if (!found) {
        return 1;
    }

    GUEST(w, F, w->view4, 0x00634c50u, 0x0062c6ffu, F + 0x39c, found);
    const uint32_t links = c->r[R_EAX];
    if (!links) {
        GUEST(w, F, w->view4, 0x00634c50u, 0x0062c71au, F + 0x39c, found);
        return 1;
    }

    for (uint32_t id = rd32(links + 8); id;) {
        uint32_t object;
        CHECK(object_data(w, F, id, 0x0062c736u, &object));
        if (!object) {
            break;
        }

        if (!type_is_12(rd32(object + 0x10))) {
            const uint32_t entry[6] = {0, id, 0, 0, t->xi, t->yi};
            CHECK(push_entry(w, V + 0x96af4, entry, 0x204, 0x84, 0x0062c7f2u));
        }

        const uint32_t next = rd32(object + 0x30);
        if (next == id || next == rd32(links + 8)) {
            PATH(linked_ring);
            GUEST(w, F, c->r[R_ECX], 0x0043ced0u, 0x0062c817u, rd32(object + 0x10));
            GUEST(w, F, c->r[R_ECX], 0x0066ef40u, 0x0062c828u, 0x0095fc74u, 3, id, c->r[R_EAX]);
            break;
        }

        id = next;
    }

    for (uint32_t id = rd32(links + 8); id;) {
        uint32_t object;
        CHECK(object_data(w, F, id, 0x0062c842u, &object));
        if (!object) {
            break;
        }

        if (type_is_12(rd32(object + 0x10))) {
            static const uint32_t slots[6] = {0x234, 0x86, 0x264, 0x8e, 0x294, 0x9a};
            CHECK(linked_entry(w, t, id, object, 1, slots, 0x0062ca51u));
        }

        const uint32_t next = rd32(object + 0x30);
        if (next == id || next == rd32(links + 8)) {
            PATH(linked_ring);
            GUEST(w, F, c->r[R_ECX], 0x0043ced0u, 0x0062ca76u, rd32(object + 0x10));
            GUEST(w, F, c->r[R_ECX], 0x0066ef40u, 0x0062ca87u, 0x0095fc74u, 3, id, c->r[R_EAX]);
            break;
        }

        id = next;
    }

    return 1;
}

/* 0062ca8a: the dynamic objects of the tile (a ring through +0x30). */
static int dynamic_objects(Walk* w, Tile* t) {
    X86* c = w->c;
    const uint32_t V = w->view, F = w->frame, first = t->dynamic;
    const uint32_t manager = rd32(0x00ad5c40u);
    int skipped = 0;
    PATH(dynamic);
    for (uint32_t id = first; id;) {
        recomp_tick(c, 40);
        uint32_t object;
        CHECK(object_data(w, F, id, 0x0062cab3u, &object));
        if (!object) {
            break;
        }

        const int32_t dx = (int32_t)(rd32(object + 0x1c) - rd32(V + 0x14) + cell(CELL_DYN_X));
        const int32_t dy = (int32_t)(rd32(object + 0x20) - rd32(V + 0x18) + cell(CELL_DYN_Y));
        const uint32_t type = rd32(object + 0x10);
        if (type_is_12(type)) {
            skipped = 1;
        } else {
            int global = 0;
            if (t->water) {
                PATH(dynamic_water);
                GUEST(w, F, rd32(0x00aab5e4u), 0x00434070u, 0x0062cb13u, type);
                if ((c->r[R_EAX] & 0xff) && !(rd32(object + 0x14) & 0x100000)) {
                    GUEST(w, F, object, rd32(rd32(object) + 0x24), 0x0062cb33u, 0x2a, 0);
                    if (!c->r[R_EAX]) {
                        GUEST(w, F, rd32(0x00aab5e4u), 0x00428440u, 0x0062cb4au, rd32(object + 0x10));
                        global = !(c->r[R_EAX] & 0xff);
                    }
                }
            }

            uint32_t entry[6];
            entry_of(entry, 0, id, dx, dy, t->xi, t->yi);
            if (global) {
                PATH(dynamic_global);
                CHECK(push_entry(w, 0x00ad7848u, entry, 0x2c4, 0xa4, 0x0062cbedu));
            } else {
                CHECK(push_entry(w, V + 0x96af4, entry, 0x2f4, 0xa6, 0x0062cc89u));
            }
        }

        const uint32_t next = rd32(object + 0x30);
        if (next == id || next == first) {
            PATH(dynamic_ring);
            GUEST(w, F, manager, 0x00603f50u, next == id ? 0x0062ccbdu : 0x0062ccd3u, t->tile);
            break;
        }

        id = next;
    }

    if (!skipped) {
        return 1;
    }

    /* 0062ccdf: the objects of type 12, second pass. */
    PATH(dynamic_type12);
    for (uint32_t id = first; id;) {
        uint32_t object;
        CHECK(object_data(w, F, id, 0x0062ccedu, &object));
        if (!object) {
            break;
        }

        const uint32_t type = rd32(object + 0x10);
        if (type_is_12(type)) {
            static const uint32_t slots[6] = {0x324, 0xae, 0x354, 0x7e, 0x384, 0x7f};
            CHECK(linked_entry(w, t, id, object, 0, slots, 0x0062cee1u));
        }

        const uint32_t next = rd32(object + 0x30);
        if (next == first) {
            GUEST(w, F, manager, 0x00603f50u, 0x0062cf06u, t->tile);
            break;
        }

        id = next;
    }

    return 1;
}

/* 0062cf20: the tile's sound/effect source (flag 0x80, rare). */
static int tile_source(Walk* w, Tile* t, double x, double y, uint16_t index_word) {
    X86* c = w->c;
    const uint32_t V = w->view, F = w->frame, sector = t->sector;
    PATH(source);
    const uint32_t sx = rd32(sector + 0x44) + ((uint32_t)t->index & 0x3f);
    const uint32_t sy = (uint32_t)(int32_t)(int16_t)((int16_t)index_word >> 6) + rd32(sector + 0x48);
    GUEST(w, F, 0x00aacf80u, 0x004a6560u, 0x0062cf51u, sx, sy, 0, 1);
    const uint32_t number = c->r[R_EAX] & 0xffff;
    const uint32_t begin = rd32(0x00ab45b8u);
    const int64_t product = (int64_t)(int32_t)(rd32(0x00ab45bcu) - begin) * 0x2e8ba2e9;
    int32_t count = (int32_t)(product >> 32) >> 4;
    count += (int32_t)((uint32_t)count >> 31);
    if (number >= (uint32_t)count) {
        return 1;
    }

    const uint32_t at = begin + number * 88;
    if (rd16(at + 8) || rd16(at + 0xc)) {
        PATH(source_rect);
        const double zoom = rdf(V + 0xb60);
        const int32_t left = (int16_t)rd16(at + 8), top = (int16_t)rd16(at + 0xa);
        int32_t px = (int32_t)ftol((double)left + x), py = (int32_t)ftol((double)top + y);
        px = (int32_t)ftol((double)px / zoom);
        py = (int32_t)ftol((double)py / zoom);
        const uint32_t wd = ftol((double)((int16_t)rd16(at + 0xc) - left) / zoom);
        const uint32_t ht = ftol((double)((int16_t)rd16(at + 0xe) - top) / zoom);
        wr32(F + 0xbc, number | 0x80000000u);
        wr32(F + 0xc0, (uint32_t)px);
        wr32(F + 0xc4, (uint32_t)py);
        wr16(F + 0xc8, (uint16_t)wd);
        wr16(F + 0xca, (uint16_t)ht);
        wr32(F + 0xcc, 0);
        wr32(F + 0xd0, 0);
        wr16(F + 0xd4, 0);
        wr16(F + 0xd6, 0);
        const uint32_t vector = V + 0x96b30, end = rd32(vector + 4);
        if (end != rd32(vector + 8)) {
            GUEST(w, F, c->r[R_ECX], 0x00632e30u, 0x0062d0e5u, end, F + 0xbc);
            wr32(vector + 4, rd32(vector + 4) + 0x1c);
        } else {
            GUEST(w, F, vector, 0x00629a30u, 0x0062d10fu, end, F + 0xbc, F + 0x97, 1, 1);
        }
    }

    const uint32_t row = rd32(0x00ab45b8u) + number * 88;
    if (!rd8(row + 0x18)) {
        return 1;
    }

    const uint32_t f = rd32(row + 0x14);
    if (f & 1) {
        return 1;
    }

    PATH(source_push);
    const uint32_t entry[6] = {0x20, (f & 2) ? 1u : 0u, 0, 0, sx, sy};
    if (f & 2) {
        return push_entry(w, V + 0x96af4, entry, 0x36c, 0x99, 0x0062d242u);
    }

    return push_entry(w, V + 0x96af4, entry, 0xd8, 0x4b, 0x0062d242u);
}

/* ------------------------------------------------------------------------------------------------- the walk */
static int inputs_in_range(X86* c, uint32_t V, uint32_t row) {
    if ((c->fpu_cw & 0xf3fu) != 0x23fu || !(c->fpu_sw & 0x20u) || c->fpu_pending || c->fpu_tag != 0xffffu) {
        return 0;
    }

    const double zoom = rdf(V + 0xb60);
    if (!tame(zoom) || zoom == 0 || !tame(rdf(row)) || !tame(rdf(row + 4)) || !tame(rdf(0x00892118u))) {
        return 0;
    }

    for (uint32_t a = 0xa70; a <= 0xa8c; a += 4) {
        if (!tame(rdf(V + a))) {
            return 0;
        }
    }

    return 1;
}

static int walk(Walk* w) {
    X86* c = w->c;
    const uint32_t V = w->view, F = w->frame, esp0 = F + 0x3fc;
    const uint32_t device = rd32(esp0 + 4), row = rd32(esp0 + 8);
    const uint8_t detail = rd8(esp0 + 12);
    w->world = rd32(rd32(0x00ad5c40u));
    w->view4 = rd32(V + 4);
    const uint32_t world_view = w->view4;
    uint32_t ws;
    CHECK(world_state(w, F, 0x0062aeacu, &ws));
    w->ws = ws;
    uint32_t flags = rd32(0x00cd7a7cu);
    if (!flags) {
        PATH(flags_guest);
        GUEST0(w, F, c->r[R_ECX], 0x00643110u, 0x0062aebau);
        flags = c->r[R_EAX];
    }

    const int night = (rd8(ws + 0x10) & 0x20) || rd8(ws + 0x9e0c);
    uint32_t texture = 0;
    uint16_t sector_word = rd16(row + 0xa);
    uint16_t index_word = rd16(row + 8);
    double x = rdf(row);
    const double y = rdf(row + 4);
    const int16_t first = (int16_t)(rd16(V + 0x96ab8) - 1);
    const int16_t last = (int16_t)(rd16(V + 0x96ac8) - rd16(V + 0x96abc) + 1);
    if (!rd32(0x00cddb5cu)) {
        PATH(mouse_guest);
        GUEST0(w, F, c->r[R_ECX], 0x00654f60u, 0x0062af32u);
    }

    {
        const double zoom = rdf(V + 0xb60);
        fcomp(c, zoom, rdf(0x00891934u));
        const uint32_t on = zoom > rdf(0x00891934u);
        const uint32_t ra = rd32(flags + 4) & 0x800u ? 1u : 0u;
        if (ra != on) {
            PATH(state_set);
            GUEST(w, F, flags, 0x00643430u, 0x0062af57u, 0x800, on);
        }
    }

    wr32(V + 0xb48, 0x3f800000u);
    wr32(V + 0xb24, 0x3f800000u);
    wr32(V + 0xb00, 0x3f800000u);
    wr32(V + 0xadc, 0x3f800000u);
    wr32(V + 0xb44, 0x3f666666u);
    wr32(V + 0xb20, 0x3f666666u);
    wr32(V + 0xafc, 0x3f666666u);
    wr32(V + 0xad8, 0x3f666666u);
    const double step = rdf(0x00892118u);
    int32_t column = 0;
    while (column < (int32_t)rd32(V + 0x96ac8)) {
        const int32_t n = (int32_t)rd32(V + 0x96ac8), index = (int16_t)index_word;
        int32_t count = index / 64 + 1;
        if (64 - index % 64 < count) {
            count = 64 - index % 64;
        }

        if (n - column < count) {
            count = n - column;
        }

        uint32_t tiles = 0;
        const int16_t s = (int16_t)sector_word;
        if (s >= 0 && s < 9) {
            const uint32_t p = rd32(V + 4u * (uint32_t)s + 0x970b0u);
            tiles = p ? rd32(p + 0x6c) : 0;
        }

        for (int32_t k = 0; k < count; ++k) {
            recomp_tick(c, 40);
            const int16_t sector = (int16_t)sector_word;
            if (sector >= 0 && sector < 9 && rd32(V + 4u * (uint32_t)sector + 0x970b0u) && tiles &&
                (int16_t)index_word <= 0xfff) {
                PATH(tiles);
                Tile t;
                memset(&t, 0, sizeof t);
                t.sector_slot = V + 4u * (uint32_t)sector + 0x970b0u;
                t.sector_word = sector_word;
                t.index = (int16_t)index_word;
                t.tile = tiles + (uint32_t)t.index * 32;
                t.chain = rd32(t.tile + 4);
                t.dynamic = rd32(t.tile + 8);
                t.layer = rd32(t.tile + 0xc);
                t.flags = rd8(t.tile + 0x1e);
                t.shift_x = (int8_t)rd8(t.tile + 0x1c);
                t.type = rd8(t.tile + 0x1f);
                t.shift_y = (int8_t)rd8(t.tile + 0x1d);
                t.xi = ftol(x);
                t.yi = ftol(y);
                /* Without detail and outside the row's column range the tile has neither a quad nor a source. */
                if (detail && first <= column && column <= last) {
                    if (!sacred_ground_skip_build(t.type)) {
                        c->budget += 80;
                        CHECK(ground_quad(w, &t, x, y, device, night, &texture));
                    }

                    CHECK(tile_effect(w, &t));
                }

                t.sector = rd32(t.sector_slot);
                uint32_t tile_record = 0;
                if (t.flags & 1) {
                    PATH(tile_record);
                    tile_position(F + 0x3dc, 0, rd32(t.sector + 0x44) + ((uint32_t)t.index & 0x3f),
                                  rd32(t.sector + 0x48) + (uint32_t)(t.index >> 6), 0);
                    uint32_t found;
                    CHECK(find_record(w, F, world_view, F + 0x3dc, 0x0062b933u, &found));
                    CHECK(record(w, F, world_view, found, 0x0062b93cu, &tile_record));
                }

                if (t.chain) {
                    CHECK(object_chain(w, &t, tile_record));
                }

                if (tile_record) {
                    const uint32_t r = (rd32(tile_record + 0x27) << 4) + rd32(world_view + 0x268);
                    if (lowest_bit(r) || (rd32(tile_record + 8) & 0x400)) {
                        CHECK(linked_objects(w, &t, tile_record));
                    }
                }

                if (t.dynamic) {
                    CHECK(dynamic_objects(w, &t));
                }

                if (t.flags & 0x80) {
                    CHECK(tile_source(w, &t, x, y, index_word));
                }
            }

            index_word = (uint16_t)(index_word - 0x3f);
            ++column;
            x = fstp32(c, x + step);
        }

        if (column >= (int32_t)rd32(V + 0x96ac8)) {
            break;
        }

        const int16_t next = (int16_t)(uint16_t)(index_word + 0x3f);
        if (next >= 0 && next <= 0x3e) {
            sector_word = (uint16_t)(sector_word - 3);
            index_word = (uint16_t)(next + 0xfc1);
        } else if (next == 0x3f) {
            sector_word = (uint16_t)(sector_word - 2);
            index_word = 0xfc0;
        } else {
            sector_word = (uint16_t)(sector_word + 1);
            index_word = (uint16_t)(next - 0x7f);
        }
    }

    /* 0062d2dc */
    CHECK(world_state(w, F, 0x0062d2e1u, &ws));
    const uint32_t shifted = rd32(ws + 0x10) >> 3;
    c->r[R_EDX] = shifted;
    if (shifted & 1) {
        PATH(end_bit);
        const uint32_t yi = ftol(y), xi = ftol(x);
        const uint32_t entry[6] = {4, 0, 0, bits_of((float)(int32_t)yi), xi, yi};
        c->fpu_sw &= (uint16_t)~0x0200u;
        const uint32_t vector = V + 0x96af4, end = rd32(vector + 4);
        if (end != rd32(vector + 8)) {
            c->r[R_ECX] = rd32(vector + 8);
            if (end) {
                for (int i = 0; i < 6; ++i) {
                    wr32(end + 4u * i, entry[i]);
                }

                c->r[R_ECX] = 0;
            }

            wr32(vector + 4, end + 0x18);
            c->r[R_EAX] = end + 0x18;
            c->r[R_EDX] = ftol_high(x);
        } else {
            PATH(end_grow);
            CHECK(push_entry(w, vector, entry, 0xd8, 0x4b, 0x0062d395u));
        }
    }

    return 1;
}

int sacred_tile_row_walk(X86* c) {
    if (RECOMP_UNLIKELY(ready < 0)) {
        ready = prepare();
    }

    const uint32_t V = c->r[R_ECX], esp0 = c->r[R_ESP];
    if (!ready || !inputs_in_range(c, V, rd32(esp0 + 8))) {
        PATH(declined);
        return 0;
    }

    PATH(walks);
    const uint32_t ebx = c->r[R_EBX], ebp = c->r[R_EBP], esi = c->r[R_ESI], edi = c->r[R_EDI];
    Walk w = {c, V, esp0 - 0x3fc, 0, 0, 0};
    c->budget += 60;
    const int done = walk(&w);
    if (done < 0) {
        return -1;
    }

    c->r[R_EBX] = ebx;
    c->r[R_EBP] = ebp;
    c->r[R_ESI] = esi;
    c->r[R_EDI] = edi;
    flags_add(c, w.frame + 0x10, 0x3ec);
    c->eip = rd32(esp0);
    c->r[R_ESP] = esp0 + 0x10;
    c->source_pc = 0x0062d39fu;
    return 1;
}
