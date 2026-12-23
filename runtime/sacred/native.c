/* Native stand-ins for hot Sacred.exe functions. The generator (tools/lift/generate.py, NATIVE_CALLS) makes a direct
 * CALL rel32 of the function run its stand-in instead of the region code; every other way in (the driver, a
 * disabled direct path) runs the generated code, so a stand-in must leave exactly what that code leaves: registers,
 * flags, ESP/EIP after the RET, and its stack stores. Generated code is pinned to the executable's hash, and so are
 * these. SACRED_EXE_NATIVE=verify runs the generated code after each stand-in and stops on any difference. */
#include "x86.h"
#include "seh.h"
#include "runtime/modules/resolution_table.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void region_00640304(X86* c);

static int verify_mode = -1;
static int verifying(void) {
    if (verify_mode < 0) {
        const char* v = getenv("SACRED_EXE_NATIVE");
        verify_mode = v && !strcmp(v, "verify");
    }

    return verify_mode;
}

/* CMP a, b */
RECOMP_HOT_INLINE void flags_cmp(X86* c, uint32_t a, uint32_t b) {
    const uint32_t r = a - b;
    c->eflags_cf = a < b;
    c->eflags_zf = r == 0;
    c->eflags_sf = r >> 31;
    c->eflags_of = ((a ^ b) & (a ^ r)) >> 31;
    c->eflags_af = ((a ^ b ^ r) >> 4) & 1u;
    c->eflags_pf = parity8(r);
}

/* 00640410  iterator __thiscall std::map<uint32_t, T>::find(const uint32_t *key); ret 4. Node: left +8, right +0xc,
 * key +0x10; the head node at [this], the root at head+4. Used by the render record caches (0x635e50, 0x635fe0),
 * which look a record up for every render list entry. */
static void find_640410(X86* c) {
    const uint32_t esp = c->r[R_ESP];
    const uint32_t key_at = rd32(esp + 4), head = rd32(c->r[R_ECX]);
    wr32(esp - 4, c->r[R_ESI]);
    wr32(esp - 8, c->r[R_EDI]);
    uint32_t node = rd32(head + 4), best = head, ecx = 0, steps = 0;
    const uint32_t key = node ? rd32(key_at) : 0;
    while (node) {
        const uint32_t node_key = rd32(node + 0x10);
        flags_cmp(c, node_key, key);
        if (node_key < key) {
            node = rd32(node + 0xc);
        } else {
            best = node;
            node = rd32(node + 8);
        }

        ++steps;
    }

    flags_cmp(c, best, head);
    uint32_t eax = head;
    if (best != head) {
        ecx = rd32(key_at);
        const uint32_t best_key = rd32(best + 0x10);
        flags_cmp(c, ecx, best_key);
        if (ecx >= best_key) {
            eax = best;
        }
    }

    c->r[R_EAX] = eax;
    c->r[R_ECX] = ecx;
    c->r[R_EDX] = best;
    c->eip = rd32(esp);
    c->r[R_ESP] = esp + 8;
    c->source_pc = 0x00640445u;
    c->budget += 12 + steps * 6;
}

static void verify(X86* c, void (*native)(X86*), void (*original)(X86*), uint32_t address, const char* name) {
    X86 before = *c;
    native(c);
    X86 mine = *c;
    *c = before;
    c->eip = address;
    original(c);
    if (c->eip != mine.eip || memcmp(c->r, mine.r, sizeof c->r) || c->eflags_cf != mine.eflags_cf ||
        c->eflags_zf != mine.eflags_zf || c->eflags_sf != mine.eflags_sf || c->eflags_of != mine.eflags_of ||
        c->eflags_af != mine.eflags_af || c->eflags_pf != mine.eflags_pf) {
        fprintf(stderr, "SACRED_EXE_NATIVE mismatch %s eip %08x/%08x", name, mine.eip, c->eip);
        for (int i = 0; i < 8; ++i) {
            fprintf(stderr, " r%d %08x/%08x", i, mine.r[i], c->r[i]);
        }

        fprintf(stderr, " flags %u%u%u%u%u%u/%u%u%u%u%u%u\n", mine.eflags_cf, mine.eflags_zf, mine.eflags_sf,
                mine.eflags_of, mine.eflags_af, mine.eflags_pf, c->eflags_cf, c->eflags_zf, c->eflags_sf, c->eflags_of,
                c->eflags_af, c->eflags_pf);
        abort();
    }
}

void sacred_native_00640410(X86* c) {
    if (RECOMP_UNLIKELY(verifying())) {
        verify(c, find_640410, region_00640304, 0x00640410u, "640410");
        return;
    }

    find_640410(c);
}

/* ADD a, b */
RECOMP_HOT_INLINE void flags_add(X86* c, uint32_t a, uint32_t b) {
    const uint64_t wide = (uint64_t)a + b;
    const uint32_t r = (uint32_t)wide;
    c->eflags_cf = (uint32_t)(wide >> 32) & 1u;
    c->eflags_zf = r == 0;
    c->eflags_sf = r >> 31;
    c->eflags_of = (~(a ^ b) & (a ^ r)) >> 31;
    c->eflags_af = ((a ^ b ^ r) >> 4) & 1u;
    c->eflags_pf = parity8(r);
}

/* 0041b510 worldState_lightAt(x, y, const uint32_t *scale), thiscall, ret 0xc: the colour of the light at a place.
 * The stand-in does the mode the lit outdoor world uses ([this+0x9e0c] clear, flags [this+0x10] & 0x20), with the
 * light index in place (0x183036c bit 0 set, 0x183037c clear); every other call is the generated code's, from the
 * entry. That mode: lightIndex_find (0x41de70, a lower bound over the 16-byte index records [0x1830370, 0x1830374)
 * by x) names an interval, whose record in front holds a list of int16 light numbers at +4/+8; a light is three
 * ints at this + 12 * (number + 0xd2c): x, y, reach. Each light with |y - light.y| <= reach adds
 * reach - _ftol(1 / (r * (1.5 - 0.5 * d2 * r * r))) to the level 32, clamped per light to 0..223 and stopping at
 * 255, where d2 is the squared distance as a signed int and r the float with the bits 0x5f3759df - (bits of
 * (float)d2 >> 1). The level picks the colour from three ramps of 256 dwords at +0xfe18, lifted by
 * 255 - [this+0x12e54], and *scale multiplies each channel >> 8.
 *
 * The x87 part is computed in doubles under the conditions of the native-double runs (runtime/cpu/x87_fast.h); when
 * they do not hold, or a result is not one such a run would keep, the call is the generated code's. Nothing is
 * written before that is decided: the stack image the function leaves is written once, at the end. That image, from
 * F = ESP - 0x20 (the frame after SUB ESP,0x10 and four pushes): the saved registers at F..F+0xc; the locals x at
 * F+0x14, the list position at F+0x10, the lights done at F+0x18 and their count at F+0x1c; the level in the first
 * argument's slot F+0x24; in the second's, F+0x28, the bits of r of the last light in reach; below F the frame of
 * lightIndex_find (its return address at F-0x18, ESI = 32 at F-0x1c, EDI at F-0x20 when the index is not empty) and
 * above it either that call's five arguments or, after a light in reach, the frame of _ftol (return address, EBP,
 * both control words, the 64-bit result). ECX and EDX are left as the last colour computation leaves them, the
 * flags as the closing ADD ESP,0x10 does. Returns 0 when the call is left to the generated code. */
void region_0041b4a0(X86* c);
static int light_at_41b510(X86* c) {
    const uint32_t entry = c->r[R_ESP], self = c->r[R_ECX], frame = entry - 0x20u;
    if (rd8(self + 0x9e0cu) || !(rd8(self + 0x10u) & 0x20u) || !(rd8(0x0183036cu) & 1u) || rd8(0x0183037cu)) {
        return 0;
    }

    const uint32_t x = rd32(entry + 4), y = rd32(entry + 8), scale = rd32(entry + 0xc);
    const uint32_t begin = rd32(0x01830370u), end = rd32(0x01830374u);
    unsigned work = 35 + 7;
    /* lightIndex_find: the first record whose x is not below ours. */
    const int32_t records = (int32_t)(end - begin) >> 4;
    uint32_t at = begin;
    if (records > 0) {
        work += 3 + 1;
        for (int32_t n = records; n > 0;) {
            const int32_t half = n >> 1;
            const uint32_t middle = at + ((uint32_t)half << 4);
            if ((int32_t)rd32(middle) < (int32_t)x) {
                at = middle + 16;
                n = n - 1 - half;
                work += 9 + 5;
            } else {
                n = half;
                work += 9 + 1;
            }
        }
    }

    work += 2;
    uint32_t sum = 0x20, count = 0, done = 0, list = 0, last_bits = 0;
    int64_t last_result = 0;
    double last_value = 0;
    unsigned in_reach = 0;
    const int interval = at != begin && at != end;
    if (!interval) {
        work += (at == begin ? 4 : 6) + 1;
    } else {
        list = rd32(at - 0xcu);
        count = (uint32_t)((int32_t)(rd32(at - 8u) - list) >> 1);
        work += 13 + (count ? 2 : 1);
    }

    if (count) {
        const double half = rdf32(0x00890670u), three_halves = rdf32(0x008909a8u), one = rdf32(0x0089066cu);
        for (;;) {
            work += 2;
            if ((int32_t)sum >= 0xff) { /* enough light: the rest of the list is not looked at */
                work += 2 + (sum == 0xffu);
                break;
            }

            const uint32_t light = self + ((uint32_t)(int32_t)(int16_t)rd16(list + 2u * done) + 0xd2cu) * 12u;
            const uint32_t light_y = rd32(light + 4), reach = rd32(light + 8);
            const uint32_t away = light_y - y, sign = (uint32_t)((int32_t)away >> 31);
            work += 14;
            if ((int32_t)((away ^ sign) - sign) <= (int32_t)reach) {
                const uint32_t dx = x - rd32(light), dy = y - light_y, d2 = dy * dy + dx * dx;
                const unsigned slot = (c->fpu_top - 1u) & 7u;
                if (RECOMP_UNLIKELY((c->fpu_cw & 0xf3fu) != 0x23fu || !(c->fpu_sw & 0x20u) || c->fpu_pending ||
                                    ftag_of(c, slot) != FTAG_EMPTY)) {
                    return 0;
                }

                const double square = (double)(int32_t)d2;
                const float single = (float)square;
                uint32_t bits;
                memcpy(&bits, &single, 4);
                bits = 0x5f3759dfu - (uint32_t)((int32_t)bits >> 1);
                if (RECOMP_UNLIKELY(!x87f_ok_f32(bits) || !x87f_ok_f32(rd32(0x00890670u)) ||
                                    !x87f_ok_f32(rd32(0x008909a8u)) || !x87f_ok_f32(rd32(0x0089066cu)))) {
                    return 0;
                }

                const double r = x87f_f32(bits), a = square * half, b = a * r, e = b * r, f = three_halves - e;
                const double g = f * r, value = one / g;
                if (RECOMP_UNLIKELY(!(x87f_ok_mul(a, square, half) & x87f_ok_mul(b, a, r) & x87f_ok_mul(e, b, r) &
                                      x87f_ok_add(f) & x87f_ok_mul(g, f, r) & x87f_ok_div(value, one, g)) ||
                                    !(value >= -0x1p63 && value < 0x1p63))) {
                    return 0;
                }

                last_result = (int64_t)value;
                last_value = value;
                last_bits = bits;
                ++in_reach;
                const uint32_t left = reach - (uint32_t)last_result;
                work += 25 + 15 + 3 + 3;
                if ((int32_t)left >= 0xe0) {
                    sum += 0xffu - 0x20u;
                    work += 2;
                } else if ((int32_t)left > 0) {
                    sum += left;
                    work += 3;
                } else {
                    work += 4;
                }
            }

            work += 10;
            if (!(++done < count)) {
                work += 3 + !((int32_t)sum > 0xff);
                break;
            }
        }
    }

    const uint32_t level = (int32_t)sum > 0xff ? 0xffu : sum;
    /* The colour of that level, lifted by the darkness setting. */
    const uint32_t ramp = self + level * 4u, darkness = rd32(self + 0x12e54u);
    uint32_t red = rd32(ramp + 0xfe18u), green = rd32(ramp + 0x10218u), blue = rd32(ramp + 0x10618u);
    work += 3;
    if (darkness == 0xffu) {
        work += 4;
    } else {
        const uint32_t lift = 0xffu - darkness;
        red = (red >> 16) + lift;
        green = (green >> 8) + lift;
        blue += lift;
        work += 18 + (red > 0xffu) + (green > 0xffu) + (blue > 0xffu ? 2 : 0);
        red = (red > 0xffu ? 0xffu : red) << 16;
        green = (green > 0xffu ? 0xffu : green) << 8;
        blue = blue > 0xffu ? 0xffu : blue;
    }

    uint32_t edx = 0;
    work += 3 + 8;
    if (scale) {
        const uint32_t factor = rd32(scale);
        red = ((factor * red) >> 8) & 0xff0000u;
        green = ((factor * green) >> 8) & 0xff00u;
        edx = factor * blue;
        blue = (edx >> 8) & 0xffu;
        work += 15;
    }

    /* Everything is decided: the stack as the function leaves it. */
    wr32(frame + 0xc, c->r[R_EBX]);
    wr32(frame + 8, c->r[R_EBP]);
    wr32(frame + 4, c->r[R_ESI]);
    wr32(frame, c->r[R_EDI]);
    wr32(frame + 0x14, x);
    wr32(frame + 0x24, sum);
    wr32(frame - 0x18u, 0x0041b7ceu);
    wr32(frame - 0x1cu, 0x20u);
    if (records > 0) {
        wr32(frame - 0x20u, c->r[R_EDI]);
    }

    if (interval) {
        wr32(frame + 0x18, done);
        wr32(frame + 0x1c, count);
        if (count) {
            wr32(frame + 0x10, list + 2u * done);
        }
    }

    if (in_reach) {
        /* The last light in reach: the bits of r, the frame of its _ftol call, and that call's x87 state (the
         * popped register keeps the quotient; C1 clear; the pointers of the routine's FISTP). */
        wr32(frame + 0x28, last_bits);
        wr32(frame - 4u, 0x0041b89eu);
        wr32(frame - 8u, self);
        wr16(frame - 10u, c->fpu_cw);
        wr16(frame - 12u, (uint16_t)(c->fpu_cw | 0xc00u));
        wr64(frame - 20u, (uint64_t)last_result);
        c->st[(c->fpu_top - 1u) & 7u] = x87f_ext(last_value);
        c->fpu_sw &= (uint16_t)~0x200u;
        c->fpu_ip = 0x0084a20du;
        c->fpu_opcode = 0x77d;
        c->fpu_cs = c->cs;
        c->fpu_dp = frame - 20u;
        c->fpu_ds = c->ds;
    } else {
        wr32(frame - 4u, 0);
        wr32(frame - 8u, y);
        wr32(frame - 0xcu, frame + 0x14);
        wr32(frame - 0x10u, end);
        wr32(frame - 0x14u, begin);
    }

    c->r[R_EAX] = blue | green | red;
    c->r[R_ECX] = green;
    c->r[R_EDX] = edx;
    c->eip = rd32(entry);
    c->r[R_ESP] = entry + 4 + 0xc;
    flags_add(c, entry - 0x10u, 0x10u);
    c->source_pc = 0x0041b9bfu;
    c->budget += work;
    return 1;
}

static struct {
    unsigned long calls, taken, compared, unfinished;
} g_light;
static void light_report(void) {
    fprintf(stderr, "SACRED_EXE_NATIVE 41b510 calls=%lu taken=%lu compared=%lu unfinished=%lu mismatches=0\n",
            g_light.calls, g_light.taken, g_light.compared, g_light.unfinished);
}

/* SACRED_EXE_NATIVE=verify: the stand-in, then (stack and context put back) the generated code, and everything
 * either leaves compared: registers, flags, EIP, the x87 state, the block accounting and the stack from the lowest
 * byte the function's callees write (F - 0x20) to the end of its arguments. */
static void light_verify(X86* c) {
    enum { below = 0x40, size = 0x50 };
    const X86 before = *c;
    const uint32_t low = c->r[R_ESP] - below;
    uint8_t stack[size], mine_stack[size];
    for (uint32_t i = 0; i < size; ++i) {
        stack[i] = rd8(low + i);
    }

    if ((++g_light.calls & 0x3fffffu) == 0) { /* the game is usually killed, not exited: report as it runs */
        light_report();
    }

    const int taken = light_at_41b510(c);
    const X86 mine = *c;
    for (uint32_t i = 0; i < size; ++i) {
        mine_stack[i] = rd8(low + i);
        wr8(low + i, stack[i]);
    }

    *c = before;
    c->eip = 0x0041b510u;
    region_0041b4a0(c);
    if (!taken) {
        return;
    }

    ++g_light.taken;
    if (c->eip != mine.eip) { /* the generated code handed a call to the driver (direct depth): it goes on there */
        ++g_light.unfinished;
        return;
    }

    ++g_light.compared;
    int bad = memcmp(c->r, mine.r, sizeof c->r) || c->eflags_cf != mine.eflags_cf || c->eflags_zf != mine.eflags_zf ||
              c->eflags_sf != mine.eflags_sf || c->eflags_of != mine.eflags_of || c->eflags_af != mine.eflags_af ||
              c->eflags_pf != mine.eflags_pf || c->eflags_df != mine.eflags_df || c->fpu_top != mine.fpu_top ||
              c->fpu_cw != mine.fpu_cw || c->fpu_sw != mine.fpu_sw || c->fpu_tag != mine.fpu_tag ||
              c->fpu_pending != mine.fpu_pending || c->fpu_opcode != mine.fpu_opcode || c->fpu_cs != mine.fpu_cs ||
              c->fpu_ds != mine.fpu_ds || c->fpu_ip != mine.fpu_ip || c->fpu_dp != mine.fpu_dp ||
              c->source_pc != mine.source_pc;
    /* The budget is equal unless a tick of the generated code offered the baton, which starts it from zero. */
    bad |= c->budget >= mine.budget - before.budget && c->budget != mine.budget;
    for (unsigned i = 0; i < 8; ++i) {
        bad |= c->st[i].signif != mine.st[i].signif || c->st[i].signExp != mine.st[i].signExp;
    }

    for (uint32_t i = 0; i < size; ++i) {
        bad |= rd8(low + i) != mine_stack[i];
    }

    if (bad) {
        fprintf(stderr, "SACRED_EXE_NATIVE mismatch 41b510 (stand-in/generated)");
        for (int i = 0; i < 8; ++i) {
            fprintf(stderr, " r%d %08x/%08x", i, mine.r[i], c->r[i]);
        }

        fprintf(stderr,
                " flags %u%u%u%u%u%u/%u%u%u%u%u%u sw %04x/%04x tag %04x/%04x top %u/%u fip %08x/%08x "
                "fdp %08x/%08x source %08x/%08x budget +%u/+%u stack",
                mine.eflags_cf, mine.eflags_zf, mine.eflags_sf, mine.eflags_of, mine.eflags_af, mine.eflags_pf,
                c->eflags_cf, c->eflags_zf, c->eflags_sf, c->eflags_of, c->eflags_af, c->eflags_pf, mine.fpu_sw,
                c->fpu_sw, mine.fpu_tag, c->fpu_tag, mine.fpu_top, c->fpu_top, mine.fpu_ip, c->fpu_ip, mine.fpu_dp,
                c->fpu_dp, mine.source_pc, c->source_pc, mine.budget - before.budget, c->budget - before.budget);
        for (uint32_t i = 0; i < size; ++i) {
            if (rd8(low + i) != mine_stack[i]) {
                fprintf(stderr, " [esp%+d] %02x/%02x", (int)i - below, mine_stack[i], rd8(low + i));
            }
        }

        fprintf(stderr, "\n");
        abort();
    }
}

void sacred_native_0041b510(X86* c) {
    if (RECOMP_UNLIKELY(verifying())) {
        light_verify(c);
        return;
    }

    if (!light_at_41b510(c)) {
        c->eip = 0x0041b510u;
        region_0041b4a0(c);
    }
}

/* The ground kept in vertex buffers on the renderer (runtime/ddraw/ground_mesh.cpp, SACRED_GROUND_MESH=0 off): the row
 * walk, the layer pass and the quad batcher's adds and texture changes inside the walk. Each returns to the generated
 * code when the ground mesh does not take the call. */
int sacred_ground_row(X86* c, int (*walk)(X86*));
int sacred_ground_layers(X86* c);
int sacred_ground_skip_quad(X86* c, unsigned argument_bytes);
void region_0062ae4f(X86* c);
void region_0062d2f0(X86* c);
void region_006291c5(X86* c);
void region_00628f7e(X86* c);
/* 0062ae90 cWorldView::renderTileRow(device, RowPos *, detail), thiscall, ret 0xc: the walk is native code
 * (tile_row.c) unless SACRED_TILE_ROW=0, inside the ground mesh's row work when that takes the call. */
int sacred_tile_row_walk(X86* c);
int sacred_tile_row_call(X86* c, int (*walk)(X86*));
void sacred_native_0062ae90(X86* c) {
    if (sacred_ground_row(c, sacred_tile_row_walk) || sacred_tile_row_call(c, sacred_tile_row_walk)) {
        return;
    }

    c->eip = 0x0062ae90u;
    region_0062ae4f(c);
}

/* 0062d3c0 cWorldView::drawTileLayers(device), thiscall, ret 4 */
void sacred_native_0062d3c0(X86* c) {
    if (sacred_ground_layers(c)) {
        return;
    }

    c->eip = 0x0062d3c0u;
    region_0062d2f0(c);
}

/* 00629180 cQuadBatcher::add(device, quad), thiscall, ret 8 */
void sacred_native_00629180(X86* c) {
    if (sacred_ground_skip_quad(c, 8)) {
        return;
    }

    c->eip = 0x00629180u;
    region_00628f7e(c);
}

/* 006292c0 cQuadBatcher::setTexture(device, handle), thiscall, ret 8 */
void sacred_native_006292c0(X86* c) {
    if (sacred_ground_skip_quad(c, 8)) {
        return;
    }

    c->eip = 0x006292c0u;
    region_006291c5(c);
}

/* 00628d50 the sprite batcher's add(device, const vertex[4]), thiscall, ret 8: a screen quad of four 32-byte
 * vertices (x, y floats at +0, +4) is culled against the screen and, when any of it may show, copied to the batch
 * with its six indices. drawObjects2 adds every sprite through it. The stand-in does that work; the call is the
 * generated code's when the batch is full enough to be drawn first ([this+0x4fb4] > 0x252: the flush through the
 * device), when the quad would not fit the vertex or index arrays, when the x87 state is not the in-game one (a
 * pending exception, the two registers the function pushes not empty) or when a value it compares is not a zero or
 * normal single (a NaN, an infinity or a denormal would raise an exception). Its x87 compares are exact on doubles:
 * those values are singles. The function's frame: ECX, EBX, ESI, EDI pushed at entry - 4 .. - 0x10; the running
 * minimum x in the first argument's slot, the maximum y in the second's, the minimum y in ECX's slot (POP ECX takes it
 * back), the maximum x on the x87 stack. SACRED_SPRITE_ADD=0 runs the generated code, verify[:N] compares the two
 * (runtime/process/native_walk.cpp). */
void region_00628d07(X86* c);
int sacred_native_call(X86* c, int id, int (*walk)(X86*));
int sacred_native_mode(int id);
void sacred_native_paths(int id, void (*print)(FILE* out));
enum { native_sprite_add = 1 }; /* runtime/process/native_walk.h */

#define SPRITE_ADD_PATHS(X)                                                                                            \
    X(entered), X(added), X(off_right_of_0), X(off_left_of_w), X(off_below_0), X(off_above_h), X(declined_full),       \
        X(declined_fit), X(declined_x87), X(declined_value)
#define SPRITE_ADD_ENUM(name) sprite_##name
#define SPRITE_ADD_NAME(name) #name
enum { SPRITE_ADD_PATHS(SPRITE_ADD_ENUM), sprite_path_count };
static const char* const sprite_path_names[] = {SPRITE_ADD_PATHS(SPRITE_ADD_NAME)};
static unsigned long sprite_paths[sprite_path_count];
static void sprite_print_paths(FILE* out) {
    for (int i = 0; i < sprite_path_count; ++i) {
        fprintf(out, "%s%s=%lu", i ? " " : "", sprite_path_names[i], sprite_paths[i]);
    }
}

/* The function's bytes (the generated code is pinned to them) and its two resolution cells: W at 00628e85, H at
 * 00628eaf. */
#define SPRITE_ADD_FNV 0x8de5ff1du
static uint32_t sprite_cell_w, sprite_cell_h;
static int sprite_ready = -1;
static int sprite_prepare(void) {
    uint32_t h = 0x811c9dc5u;
    for (uint32_t a = 0x00628d50u; a < 0x00628f85u; ++a) {
        h = (h ^ rd8(a)) * 0x01000193u;
    }

    if (SPRITE_ADD_FNV && h != SPRITE_ADD_FNV) {
        fprintf(stderr, "SACRED_SPRITE_ADD the code differs from the pinned one (%08x): off\n", h);
        return 0;
    }

    if (!SPRITE_ADD_FNV) {
        fprintf(stderr, "SACRED_SPRITE_ADD pinned code fnv %08x\n", h);
    }

    for (unsigned i = 0; i < resolution_site_count; ++i) {
        if (resolution_sites[i].address == 0x00628e85u) {
            sprite_cell_w = resolution_sites[i].cell;
        } else if (resolution_sites[i].address == 0x00628eafu) {
            sprite_cell_h = resolution_sites[i].cell;
        }
    }

    if (!sprite_cell_w || !sprite_cell_h) {
        fprintf(stderr, "SACRED_SPRITE_ADD no resolution cells: off\n");
        return 0;
    }

    sacred_native_paths(native_sprite_add, sprite_print_paths);
    return 1;
}

/* FCOMP/FCOM on singles: C3 equal, C0 less (C2 0: nothing is unordered here), C1 cleared. */
RECOMP_HOT_INLINE uint16_t sprite_compare(uint16_t sw, double a, double b) {
    return (uint16_t)((sw & ~0x4700u) | (a == b ? 0x4000u : 0u) | (a < b ? 0x100u : 0u));
}

/* Whether the stand-in leaves the call to the generated code (it checks this before it changes anything); verify
 * mode compares only the calls it takes: the flush path draws through the renderer, which a forked child cannot. */
static int sprite_declines(const X86* c) {
    const uint32_t entry = c->r[R_ESP], self = c->r[R_ECX];
    const uint32_t indices = rd32(self + 0x4fb4u), vertices = rd32(self + 0x4fb0u), quad = rd32(entry + 8);
    if (indices > 0x252u) { /* the flush path, or (with no vertices) indices that may run into the counters */
        return sprite_declined_full;
    }

    const uint32_t to = self + (vertices << 5);
    if (vertices > 0x254u || c->eflags_df || (quad < to + 0x80u && to < quad + 0x80u)) {
        return sprite_declined_fit;
    }

    const unsigned top = c->fpu_top;
    if (RECOMP_UNLIKELY((c->fpu_cw & 0xf3fu) != 0x23fu || c->fpu_pending || ftag_of(c, (top - 1u) & 7u) != FTAG_EMPTY ||
                        ftag_of(c, (top - 2u) & 7u) != FTAG_EMPTY)) {
        return sprite_declined_x87;
    }

    int ok = x87f_ok_f32(rd32(0x00890668u)) & x87f_ok_f32(rd32(sprite_cell_w)) & x87f_ok_f32(rd32(sprite_cell_h));
    for (uint32_t i = 0; i < 4; ++i) {
        ok &= x87f_ok_f32(rd32(quad + 32u * i)) & x87f_ok_f32(rd32(quad + 32u * i + 4u));
    }

    return ok ? 0 : sprite_declined_value;
}

static int sprite_add_628d50(X86* c) {
    ++sprite_paths[sprite_entered];
    const int declined = sprite_declines(c);
    if (declined) {
        ++sprite_paths[declined];
        return 0;
    }

    const uint32_t entry = c->r[R_ESP], self = c->r[R_ECX];
    const uint32_t indices = rd32(self + 0x4fb4u), vertices = rd32(self + 0x4fb0u), quad = rd32(entry + 8);
    const uint32_t to = self + (vertices << 5);
    const unsigned top = c->fpu_top, s1 = (top - 1u) & 7u, s2 = (top - 2u) & 7u;
    uint32_t xs[4], ys[4];
    for (uint32_t i = 0; i < 4; ++i) {
        xs[i] = rd32(quad + 32u * i);
        ys[i] = rd32(quad + 32u * i + 4u);
    }

    const uint32_t zero = rd32(0x00890668u), w = rd32(sprite_cell_w), h = rd32(sprite_cell_h);
    /* The bounds, as the loop over vertices 1..3 finds them (the else branches matter: a vertex that lowers the
     * minimum is not compared with the maximum). EAX's low word is the status word of each FNSTSW. */
    uint16_t sw = c->fpu_sw;
    const uint32_t loop_ax_top = ((top - 1u) & 7u) << 11, ax_top = (top & 7u) << 11;
    uint32_t min_x = xs[0], max_x = xs[0], min_y = ys[0], max_y = ys[0], eax = ys[0];
    unsigned work = 7 + 10 + 3 * 3;
#define SPRITE_FNSTSW(t) (eax = (eax & 0xffff0000u) | (uint32_t)(uint16_t)((sw & ~0x3800u) | (t)))
    for (int i = 1; i < 4; ++i) {
        const double x = x87f_f32(xs[i]), y = x87f_f32(ys[i]);
        sw = sprite_compare(sw, x, x87f_f32(min_x));
        SPRITE_FNSTSW(loop_ax_top);
        work += 5;
        if (sw & 0x100u) {
            min_x = xs[i];
            eax = xs[i];
            work += 3;
        } else {
            sw = sprite_compare(sw, x87f_f32(max_x), x);
            SPRITE_FNSTSW(loop_ax_top);
            work += 4;
            if (sw & 0x100u) {
                max_x = xs[i];
                work += 2;
            }
        }

        sw = sprite_compare(sw, y, x87f_f32(min_y));
        SPRITE_FNSTSW(loop_ax_top);
        work += 5;
        if (sw & 0x100u) {
            min_y = ys[i];
            eax = ys[i];
            work += 3;
        } else {
            sw = sprite_compare(sw, y, x87f_f32(max_y));
            SPRITE_FNSTSW(loop_ax_top);
            work += 5;
            if (!(sw & 0x4100u)) {
                max_y = ys[i];
                eax = ys[i];
                work += 2;
            }
        }
    }

    /* The culls: each a compare, FNSTSW and TEST AH; the first off-screen one leaves for the epilogue. The slot below
     * the stack top keeps the maximum x the first one pops, then each value loaded and popped after it. */
    double st1 = x87f_f32(max_x);
    uint32_t last_ip = 0x00628e70u, last_dp = 0x00890668u, test;
    int path;
    sw = sprite_compare(sw, st1, x87f_f32(zero));
    SPRITE_FNSTSW(ax_top);
    test = (eax >> 8) & 0x41u;
    work += 4;
    if (test) {
        path = sprite_off_right_of_0;
    } else {
        st1 = x87f_f32(min_x);
        sw = sprite_compare(sw, st1, x87f_f32(w));
        SPRITE_FNSTSW(ax_top);
        test = (eax >> 8) & 1u;
        last_ip = 0x00628e85u, last_dp = sprite_cell_w;
        work += 5;
        if (!test) {
            path = sprite_off_left_of_w;
        } else {
            st1 = x87f_f32(max_y);
            sw = sprite_compare(sw, st1, x87f_f32(zero));
            SPRITE_FNSTSW(ax_top);
            test = (eax >> 8) & 0x41u;
            last_ip = 0x00628e9au, last_dp = 0x00890668u;
            work += 5;
            if (test) {
                path = sprite_off_below_0;
            } else {
                st1 = x87f_f32(min_y);
                sw = sprite_compare(sw, st1, x87f_f32(h));
                SPRITE_FNSTSW(ax_top);
                test = (eax >> 8) & 1u;
                last_ip = 0x00628eafu, last_dp = sprite_cell_h;
                work += 5;
                path = test ? sprite_added : sprite_off_above_h;
            }
        }
    }
#undef SPRITE_FNSTSW

    /* Everything is decided: memory, then the state the epilogue leaves. */
    wr32(entry - 4u, min_y);
    wr32(entry - 8u, c->r[R_EBX]);
    wr32(entry - 0xcu, c->r[R_ESI]);
    wr32(entry - 0x10u, c->r[R_EDI]);
    wr32(entry + 4u, min_x);
    wr32(entry + 8u, max_y);
    if (path == sprite_added) {
        for (uint32_t i = 0; i < 0x80u; i += 4) {
            wr32(to + i, rd32(quad + i));
        }

        const uint32_t at = self + indices * 2u + 0x4b00u, v = vertices;
        wr16(at, (uint16_t)v);
        wr16(at + 2u, (uint16_t)(v + 1u));
        wr16(at + 4u, (uint16_t)(v + 2u));
        wr16(at + 6u, (uint16_t)(v + 2u));
        wr16(at + 8u, (uint16_t)(v + 1u));
        wr16(at + 0xau, (uint16_t)(v + 3u));
        wr32(self + 0x4fb4u, indices + 6u);
        wr32(self + 0x4fb0u, vertices + 4u);
        c->r[R_EAX] = vertices + 4u;
        c->r[R_EDX] = (indices & 0xffff0000u) | ((vertices + 3u) & 0xffffu);
        flags_add(c, vertices, 4u);
        work += 34;
    } else {
        c->r[R_EAX] = eax;
        c->r[R_EDX] = 0;
        c->eflags_cf = 0;
        c->eflags_of = 0;
        c->eflags_zf = test == 0;
        c->eflags_sf = 0;
        c->eflags_pf = parity8(test);
        c->eflags_af = 0; /* the loop's last DEC EDX (1 -> 0) */
    }

    ++sprite_paths[path];
    c->r[R_ECX] = min_y;
    c->st[s1] = x87f_ext(st1);
    c->st[s2] = x87f_ext(x87f_f32(ys[3]));
    c->fpu_sw = sw;
    c->fpu_ip = last_ip;
    c->fpu_opcode = 0x1d;
    c->fpu_cs = c->cs;
    c->fpu_dp = last_dp;
    c->fpu_ds = c->ds;
    c->eip = rd32(entry);
    c->r[R_ESP] = entry + 12u;
    c->source_pc = 0x00628f82u;
    recomp_tick(c, work + 5);
    return 1;
}

void sacred_native_00628d50(X86* c) {
    static int mode = -1;
    if (RECOMP_UNLIKELY(mode < 0)) {
        mode = sacred_native_mode(native_sprite_add);
    }

    if (mode) {
        if (RECOMP_UNLIKELY(sprite_ready < 0)) {
            sprite_ready = sprite_prepare();
        }

        if (sprite_ready) {
            if (RECOMP_UNLIKELY(mode == 2)) {
                const int declined = sprite_declines(c);
                if (!declined) {
                    sacred_native_call(c, native_sprite_add, sprite_add_628d50);
                    return;
                }

                ++sprite_paths[sprite_entered];
                ++sprite_paths[declined];
            } else if (sprite_add_628d50(c)) {
                return;
            }
        }
    }

    c->eip = 0x00628d50u;
    region_00628d07(c);
}

/* The least recently used entry of a render record cache (0x635e50: stamp +0x54, 0x635fe0: stamp +0x10 records,
 * stamp +0x24), as the eviction loop finds it once the cache is full: the first node in key order with the smallest
 * stamp, walking from head->left with the tree successor 0x833de0 (right +0xc then left +8, else up the parents
 * +4). The generated loop calls that successor once a node, and a cache of 0x5000 (HD) entries made every miss a
 * walk of 20 K calls: entering a new area missed often enough for 30-50 ms frames. A NATIVE_JUMPS check in front
 * of the loop (generate.py) runs this and continues after it with the registers the loop leaves: ESI the node,
 * EAX = ECX = the head, EDX what the last successor call left in it (sacred_record_lru_edx, unchanged for an empty
 * map), the flags of the final CMP EAX,ECX. */
uint32_t sacred_record_lru_edx;
uint32_t sacred_record_lru(uint32_t head, uint32_t stamp, uint32_t edx) {
    uint32_t esi = rd32(head + 8), node = esi;
    sacred_record_lru_edx = edx;
    while (node != head) {
        if (rd32(node + stamp) < rd32(esi + stamp)) {
            esi = node;
        }

        uint32_t next = rd32(node + 0xc);
        if (next) {
            for (uint32_t left = rd32(next + 8); left; left = rd32(next + 8)) {
                next = left;
            }

            sacred_record_lru_edx = next; /* the successor's EDX: the last node it loaded */
        } else {
            uint32_t x = node, parent = rd32(x + 4);
            while (x == rd32(parent + 0xc)) {
                x = parent;
                parent = rd32(parent + 4);
            }

            sacred_record_lru_edx = rd32(x + 0xc); /* the successor's EDX: the right child it compared */
            next = sacred_record_lru_edx != parent ? parent : x;
        }

        node = next;
    }

    return esi;
}

/* Quest runes that favour the hero's build (QUEST_RUNES, tools/lift/generate.py NATIVE_JUMPS[0x45fbbc]).
 * rune_for_class (0x45f410) gives every rune of the class's list the same chance. Weighted sampling by rejection:
 * the type it accepted is kept with the chance weight / largest weight, else the function draws again. The weight is
 * the local hero's own level of the rune's art plus one (the runes read, record byte +6, not the items' bonus): an art
 * the hero does not have weighs 1, the original chance, and each rune read adds 1; an art at the highest level (255,
 * the game reads no rune above it) weighs 1 again. After too many draws, or for anything but the local hero's class
 * the type stays. mode: 1 on, 2 on with a line on stderr for each decision. */
static uint32_t quest_rune_draws, quest_rune_seed;

static uint32_t quest_rune_random(void) {
    if (!quest_rune_seed) {
        quest_rune_seed = (uint32_t)time(NULL) * 2654435761u | 1u;
    }

    quest_rune_seed ^= quest_rune_seed << 13;
    quest_rune_seed ^= quest_rune_seed >> 17;
    quest_rune_seed ^= quest_rune_seed << 5;
    return quest_rune_seed;
}

static uint32_t quest_rune_weight(uint32_t level) {
    return level >= 0xffu ? 1u : level + 1u;
}

int sacred_quest_rune_reject(uint32_t type, uint32_t hero_class, uint32_t mode) {
    enum { most_draws = 400 };
    /* the art of the rune type: u16 at +0x6a of its 0x80-byte record in the type manager (0x43af10) */
    const uint32_t types = rd32(0x00aab5e4u);
    uint32_t art = types && type > 0 && type < 0x7e60u ? rd16(types + type * 0x80u + 0x6au) : 0;
    /* the local hero (object_manager_local_hero 0x603e30): the session's player index into the object manager */
    const uint32_t session = rd32(0x0182ebe8u), manager = rd32(0x00ad5c40u);
    const uint32_t index = session ? rd32(session + 0x14u) : 0;
    const uint32_t first = manager ? rd32(manager + 4u) : 0, last = manager ? rd32(manager + 8u) : 0;
    const uint32_t hero = index && first && index < (last - first) / 4u ? rd32(first + index * 4u) : 0;
    if (!art || !hero || rd32(hero + 0x10u) != hero_class) {
        quest_rune_draws = 0;
        return 0;
    }

    /* hero_stats_art_level (0x580a10): two art ids stand for an art of each class */
    static const uint16_t art_0x425[9] = {0x42d, 0x421, 0, 0x429, 0, 0x431, 0x431, 0x436, 0x442};
    static const uint16_t art_0x426[9] = {0x42e, 0x422, 0, 0x42a, 0, 0x432, 0x432, 0x437, 0x443};
    if ((art == 0x425u || art == 0x426u) && hero_class >= 1u && hero_class <= 9u) {
        const uint16_t mapped = (art == 0x425u ? art_0x425 : art_0x426)[hero_class - 1u];
        art = mapped ? mapped : art;
    }

    /* the hero's arts: 0x16-byte records (id u16 +4, own level u8 +6) from statistics +0x102 to +0x106 */
    const uint32_t stats = hero + 0x3a8u;
    const uint32_t begin = rd32(stats + 0x102u), end = rd32(stats + 0x106u);
    const uint32_t count = begin && end > begin ? (end - begin) / 0x16u : 0;
    uint32_t largest = 1, level = 0;
    for (uint32_t i = 0; i < count && i < 512u; ++i) {
        const uint32_t record = begin + i * 0x16u, own = rd8(record + 6u);
        if (quest_rune_weight(own) > largest) {
            largest = quest_rune_weight(own);
        }

        if (rd16(record + 4u) == art) {
            level = own;
        }
    }

    const uint32_t weight = quest_rune_weight(level);
    const int reject = largest && ++quest_rune_draws < most_draws && quest_rune_random() % largest >= weight;
    if (mode == 2u) {
        fprintf(stderr, "QUEST_RUNES type=%#x art=%#x level=%u weight=%u/%u draw=%u %s\n", type, art, level, weight,
                largest, quest_rune_draws, reject ? "again" : "kept");
    }

    if (!reject) {
        quest_rune_draws = 0;
    }

    return reject;
}

/* Quest runes of the hero's own class (FIX_BUGS bit 0, tools/lift/generate.py NATIVE_STEPS[0x45fa4c]). The lists of
 * rune_for_class (0x45f410) give the Seraphim a Battle Mage rune (0x1521 Lightning Strike), the Battle Mage a Wood
 * Elf rune (0x1501 Companion of the Woods) and a Seraphim rune (0x1515 Strength of Faith), the Dark Elf a Wood Elf
 * rune (0x1529 Call of the Ancestors) and the Wood Elf a Battle Mage rune (0x151b Cataract of Agility): a hero cannot
 * read those (cItemUpgrade::receive_event 0x5cd100 checks the art's class mask), and never gets those runes of its
 * own from a quest; the Seraphim's 0x1514 (Light) is in no list. The type is drawn again, each entry with the same
 * chance, from the class's list with those entries where they belong (the art of each checked in Items.pak: record
 * +0x6a, class mask of the art record). The other classes' lists are right and stay. Entries whose art is 0 (0x1507,
 * 0x15bc; also 0x15f6, 0x1689 of other lists) stay as well: the function draws again for those, as before. */
uint32_t sacred_quest_rune_own_class(uint32_t type, uint32_t hero_class) {
    static const uint16_t seraphim[] = {0x150b, 0x150f, 0x1511, 0x1512, 0x1513, 0x1514, 0x1515, 0x1516, 0x15c1,
                                        0x15c2, 0x15c3, 0x15c4, 0x15c5, 0x15eb, 0x15ec, 0x15ed, 0x15ee};
    static const uint16_t battle_mage[] = {0x14ff, 0x1500, 0x1502, 0x1503, 0x1505, 0x1507, 0x1509,
                                           0x1510, 0x1517, 0x1518, 0x1519, 0x151a, 0x151b, 0x151c,
                                           0x151d, 0x151e, 0x151f, 0x1520, 0x1521, 0x1522, 0x1523};
    static const uint16_t dark_elf[] = {0x15bd, 0x15be, 0x15bf, 0x15c0, 0x15c8, 0x15c9, 0x15ca, 0x15cb,
                                        0x15cc, 0x15cd, 0x15ce, 0x15cf, 0x15d0, 0x15d1, 0x15d2, 0x15d3};
    static const uint16_t wood_elf[] = {0x1501, 0x1524, 0x1525, 0x1526, 0x1527, 0x1528, 0x1529, 0x152a, 0x15b9,
                                        0x15ba, 0x15bb, 0x15bc, 0x15f7, 0x15f8, 0x15f9, 0x15fa, 0x15fb};
    const uint16_t* list = NULL;
    uint32_t count = 0;
    switch (hero_class) {
    case 1:
        list = seraphim, count = sizeof seraphim / sizeof *seraphim;
        break;
    case 3:
        list = battle_mage, count = sizeof battle_mage / sizeof *battle_mage;
        break;
    case 4:
        list = dark_elf, count = sizeof dark_elf / sizeof *dark_elf;
        break;
    case 5:
        list = wood_elf, count = sizeof wood_elf / sizeof *wood_elf;
        break;
    default:
        return type;
    }

    return list[quest_rune_random() % count];
}

/* Saved animation parameters (FIX_BUGS bit 1, tools/lift/generate.py NATIVE_STEPS[0x4500da]): cObject3D_serialize
 * has read the speed, loop count and clock it saved (doubles at [ESP + 0x10], [ESP + 0x18], [ESP + 0x28]) and is
 * about to pass speed and loops to the sequence's attach. A save of the original holds, for every object whose
 * control it could not read, one stale stack value three times (0, or anything up to 3.3e7), and objects loaded with
 * such a speed save it again multiplied by the game speed. A live control's speed is a small multiple of the game
 * speed (1.25 to 2.6 in the saves checked; it grows by 1.25 at each load, so 1000 is some thirty loads away) and its
 * loop count 1 or the attach's clamp of 10000. Values outside that, or three equal values, become what the attach of
 * a new object gets: speed 1 and one loop. */
void sacred_animation_load(uint32_t esp) {
    const uint64_t speed_bits = rd64(esp + 0x10), loops_bits = rd64(esp + 0x18), clock_bits = rd64(esp + 0x28);
    double speed, loops;
    memcpy(&speed, &speed_bits, 8);
    memcpy(&loops, &loops_bits, 8);
    const int stale = speed_bits == loops_bits && loops_bits == clock_bits;
    if (stale || !(speed > 0 && speed <= 1000) || !(loops >= 0 && loops <= 10000)) {
        wr64(esp + 0x10, 0x3ff0000000000000ull);
        wr64(esp + 0x18, 0x3ff0000000000000ull);
    }
}

/* Weapon slots of a loaded hero (FIX_BUGS bit 3, tools/lift/generate.py NATIVE_STEPS[0x5ddc79]): 5 slots of 2 hands
 * from cInventoryEntry +0xc18, each an item number and the 64-bit handle of its model. The block has just been read
 * from a save; its handles belong to the process that wrote it, and the game is about to delete the models they name.
 */
void sacred_weapon_slots_load(uint32_t entry) {
    for (uint32_t i = 0; i < 10; ++i) {
        wr64(entry + 0xc18u + i * 12u + 4u, 0);
    }
}

/* An order on its way to a creature (FIX_BUGS, tools/lift/generate.py HELD_ORDER; runtime/modules/held_order.h): a
 * move order that the hero is about to throw away, because an art keeps it busy, is copied into the runtime's block
 * (the cOrder, then the held flag, then the hero). A later order of the player replaces it: another place, a stop
 * (a move to 0, 0, what letting go of a long pressed button sends), a target, an item, an art. */
void sacred_held_order(uint32_t block, uint32_t creature, uint32_t order) {
    const uint32_t type = rd32(order + 4u);
    if (creature != rd32(block + 0x48u)) {
        return;
    }

    if (type == 4u) {
        const int held = (rd32(creature + 0x200u) & 0x10u) && (rd32(order + 0x18u) || rd32(order + 0x1cu));
        for (uint32_t i = 0; held && i < 0x44u; i += 4u) {
            wr32(block + i, rd32(order + i));
        }

        wr32(block + 0x44u, (uint32_t)held);
    } else if (type == 5u || (type >= 7u && type <= 9u) || type == 0x105u) {
        wr32(block + 0x44u, 0);
    }
}

/* The shared stash (SHARED_STASH, runtime/modules/shared_stash.h; tools/lift/generate.py SHARED_STASH_*). Its
 * entry is a cInventoryEntry: cells of 12 bytes from +0x18 (the object number of an item in the cell of its top left
 * corner), width and height u16 at +0x115c and +0x115e. */
int sacred_shared_stash_holds(uint32_t entry, uint32_t object) {
    const uint32_t ref = rd32(object + 0xcu);
    const uint32_t cells = (uint32_t)rd16(entry + 0x115cu) * rd16(entry + 0x115eu);
    for (uint32_t i = 0; ref && i < cells && i < 370u; ++i) {
        if (rd32(entry + 0x18u + i * 12u) == ref) {
            return 1;
        }
    }

    return 0;
}

/* A mouse event of cUI_Chest::receive_event (+4 the button, 0 the left one; +8, +0xc the screen position) on the
 * toggle button's rectangle: the click is the runtime's. */
int sacred_shared_stash_click(uint32_t event) {
    const uint32_t from = rd32(0x01831fe4u), to = rd32(0x01831fe8u);
    const int32_t x = (int32_t)rd32(event + 8u), y = (int32_t)rd32(event + 0xcu);
    if (!to || rd32(event + 4u) != 0 || x < (int32_t)(from & 0xffffu) || y < (int32_t)(from >> 16) ||
        x >= (int32_t)(to & 0xffffu) || y >= (int32_t)(to >> 16)) {
        return 0;
    }

    wr32(0x01831fecu, 1);
    return 1;
}

/* A quest item (object flags +0x14 bit 0x800, the tooltip's "quest item" test at 0x5c5612) may not go into the
 * shared stash. The object of a number: cObjectManager (0xad5c40) +4, its table of objects. */
int sacred_shared_stash_refuses(uint32_t ref) {
    const uint32_t manager = rd32(0x00ad5c40u);
    const uint32_t first = manager ? rd32(manager + 4u) : 0, last = manager ? rd32(manager + 8u) : 0;
    const uint32_t object = ref && first && ref < (last - first) / 4u ? rd32(first + ref * 4u) : 0;
    return object && (rd32(object + 0x14u) & 0x800u) != 0;
}
