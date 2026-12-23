/* simd_float's host path (runtime/cpu/simd.cpp) against its SoftFloat reference: every result bit, the status register
 * and the flags must match, for operands the host path takes and for its boundaries. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "x86.h"

uint8_t* g_mem;
uint32_t g_watch_base, g_watch_len, g_dirty_count;
RecompDirty g_dirty[RECOMP_DIRTY_SLOTS];
void recomp_watch_hit(uint32_t a, uint32_t n, uint64_t v) {
    (void)a;
    (void)n;
    (void)v;
}

void recomp_null_access(uint32_t a, int write) {
    (void)a;
    (void)write;
    abort();
}

static int errors_raised;
void recomp_fpu_error(X86* c) {
    (void)c;
    ++errors_raised;
}

uint32_t simd_float_reference(X86* c, uint32_t a, uint32_t b, enum SimdOperation op, int now);

static uint64_t state = UINT64_C(0x9e3779b97f4a7c15);
static uint64_t next(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

/* Zeros, the smallest and largest numbers, infinities, NaNs and their neighbours. */
static const uint32_t edges[] = {0,          1,          0x007fffff, 0x00800000, 0x00800001, 0x00ffffff,
                                 0x01000000, 0x01000001, 0x3f7fffff, 0x3f800000, 0x3f800001, 0x4b7fffff,
                                 0x4effffff, 0x4f000000, 0x7e7fffff, 0x7e800000, 0x7effffff, 0x7f000000,
                                 0x7f7fffff, 0x7f800000, 0x7f800001, 0x7fc00000, 0x7fffffff};

static uint32_t operand(void) {
    const uint64_t r = next();
    const uint32_t sign = (uint32_t)(r >> 63) << 31;
    switch (r & 7) {
    case 0:
        return sign | edges[(r >> 8) % (sizeof edges / sizeof *edges)];
    case 1:
        return (uint32_t)(r >> 16); /* any pattern */
    case 2:
        return sign | ((uint32_t)(r >> 8) & 0x01ffffffu); /* around the smallest normal number */
    case 3:
        return sign | (0x3f800000u + (((uint32_t)(r >> 8) & 0xffu) << 16)); /* short significands: exact results */
    default:
        return sign | (((uint32_t)(r >> 8) & 0x007fffffu) | (uint32_t)(112 + (r >> 40) % 32) << 23);
    }
}

int main(void) {
    static const uint32_t control[] = {0x1f80, 0x1fa0, 0x1fa0, 0x1fa0, 0x1fbf, 0x9fe0, 0x3fa0, 0x7fa0, 0x0fa0, 0x0020};
    static X86 fast, slow;
    unsigned long done = 0, failed = 0;
    for (unsigned long i = 0; i < 8000000ul && failed < 20; ++i) {
        const uint32_t a = operand(), b = operand();
        const enum SimdOperation op = (enum SimdOperation)(next() % (SIMD_COMIS + 1));
        const uint64_t r = next();
        const int now = (r & 3) == 0;
        fast.mxcsr = slow.mxcsr = control[(r >> 8) % (sizeof control / sizeof *control)];
        fast.eflags_cf = slow.eflags_cf = (r >> 20) & 1;
        fast.eflags_zf = slow.eflags_zf = (r >> 21) & 1;
        errors_raised = 0;
        const uint32_t got = simd_float(&fast, a, b, op, now);
        const int got_errors = errors_raised;
        errors_raised = 0;
        const uint32_t want = simd_float_reference(&slow, a, b, op, now);
        ++done;
        if (got != want || got_errors != errors_raised || memcmp(&fast, &slow, sizeof fast)) {
            ++failed;
            printf("op %d now %d a %08x b %08x: %08x, not %08x; mxcsr %x, not %x; errors %d, not %d\n", (int)op, now, a,
                   b, got, want, fast.mxcsr, slow.mxcsr, got_errors, errors_raised);
        }
    }

    printf("simd_float: %lu operations, %lu differ\n", done, failed);
    return failed ? 1 : 0;
}
