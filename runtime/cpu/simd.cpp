#include "softfloat_bridge.h"
#include <cmath>
#include <cstring>

// Also called by tests/cpu/simd_tests.c.
extern "C" uint32_t simd_float_reference(X86* c, uint32_t a, uint32_t b, enum SimdOperation op, int now);

// The reference: every operand, rounding mode and exception of SSE and 3DNow! in SoftFloat.
uint32_t simd_float_reference(X86* c, uint32_t a, uint32_t b, enum SimdOperation op, int now) {
    softfloat_status_t status{};
    status.softfloat_exceptionMasks = now ? 63 : (c->mxcsr >> 7) & 63;
    status.softfloat_roundingMode = now ? (unsigned)softfloat_round_near_even : (c->mxcsr >> 13) & 3;
    status.softfloat_denormals_are_zeros = !now && (c->mxcsr & 0x40);
    status.softfloat_flush_underflow_to_zero = !now && (c->mxcsr & 0x8000);
    uint32_t result = 0;
    int relation;
    switch (op) {
    case SIMD_ADD:
        result = f32_add(a, b, &status);
        break;
    case SIMD_SUB:
        result = f32_sub(a, b, &status);
        break;
    case SIMD_MUL:
        result = f32_mul(a, b, &status);
        break;
    case SIMD_MIN:
        result = now ? (f32_compare(b, a, 0, &status) < 0 ? b : a) : f32_min(a, b, &status);
        break;
    case SIMD_MAX:
        result = now ? (f32_compare(a, b, 0, &status) < 0 ? b : a) : f32_max(a, b, &status);
        break;
    case SIMD_CMP_EQ:
    case SIMD_CMP_GT:
    case SIMD_CMP_GE:
    case SIMD_CMP_NE:
    case SIMD_COMIS:
        relation = f32_compare(a, b, op == SIMD_CMP_NE, &status);
        if (op == SIMD_COMIS) {
            c->eflags_of = c->eflags_af = c->eflags_sf = 0;
            c->eflags_zf = relation == 0 || relation == 2;
            c->eflags_pf = relation == 2;
            c->eflags_cf = relation < 0 || relation == 2;
        } else {
            bool match = op == SIMD_CMP_EQ   ? relation == 0
                         : op == SIMD_CMP_GT ? relation == 1
                         : op == SIMD_CMP_GE ? relation == 0 || relation == 1
                                             : relation != 0;
            result = match ? UINT32_MAX : 0;
        }

        break;
    case SIMD_FROM_INT:
        result = i32_to_f32((int32_t)b, &status);
        break;
    case SIMD_TO_INT:
        result = (uint32_t)f32_to_i32(b, softfloat_round_minMag, true, &status);
        if (now && (status.softfloat_exceptionFlags & softfloat_flag_invalid)) {
            bool nan = (b & 0x7fffffffu) > 0x7f800000u;
            result = (b >> 31) && !nan ? 0x80000000u : 0x7fffffffu;
        }

        break;
    case SIMD_RCP:
    case SIMD_RSQRT: {
        /* Operation-specific QEMU policy: software binary32 divide/sqrt,
         * guest MXCSR RC/FTZ/DAZ (fixed 3DNow mode), no new exceptions. */
        uint32_t divisor = op == SIMD_RSQRT ? f32_sqrt(b, &status) : b;
        result = f32_div(0x3f800000, divisor, &status);
        status.softfloat_exceptionFlags = 0;
        break;
    }
    default:
        __builtin_trap();
    }

    if (!now) {
        c->mxcsr |= softfloat_getExceptionFlags(&status) & 63;
        if (softfloat_getExceptionFlags(&status) & ~status.softfloat_exceptionMasks & 63) {
            recomp_fpu_error(c);
        }
    }

    return result;
}

static float host_float(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

static uint32_t guest_float(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// Zero or a normal number: no invalid or denormal operand.
static bool plain(uint32_t bits) {
    const uint32_t magnitude = bits & 0x7fffffffu;
    return !magnitude || magnitude - 0x00800000u < 0x7f000000u;
}

// A normal result with room to the smallest and the largest one, so that rounding neither under- nor overflowed.
static bool clear(uint32_t bits) {
    return (bits & 0x7fffffffu) - 0x01000000u < 0x7e000000u;
}

// The host computes binary32 as the guest does when both round to nearest, and the only exception plain operands with
// a clear result can raise is "inexact". So the host's result stands for SSE when that exception is masked and its
// sticky flag already set, as it is after the first few operations of a run; 3DNow! raises none. Everything else goes
// to the reference.
uint32_t simd_float(X86* c, uint32_t a, uint32_t b, enum SimdOperation op, int now) {
    if (RECOMP_LIKELY(now || (c->mxcsr & 0x7020u) == 0x1020u)) {
        uint32_t result;
        switch (op) {
        case SIMD_ADD:
        case SIMD_SUB:
            if (plain(a) && plain(b)) {
                result = guest_float(op == SIMD_ADD ? host_float(a) + host_float(b) : host_float(a) - host_float(b));
                if (clear(result) || !(result & 0x7fffffffu)) { // a zero sum is exact
                    return result;
                }
            }

            break;
        case SIMD_MUL:
            if (plain(a) && plain(b)) {
                result = guest_float(host_float(a) * host_float(b));
                if (clear(result) || !(a & 0x7fffffffu) || !(b & 0x7fffffffu)) {
                    return result;
                }
            }

            break;
        case SIMD_RCP:
            if (clear(b)) {
                result = guest_float(1.0f / host_float(b));
                if (clear(result)) {
                    return result;
                }
            }

            break;
        case SIMD_RSQRT:
            if (clear(b) && !(b >> 31)) {
                return guest_float(1.0f / std::sqrt(host_float(b)));
            }

            break;
        default:
            break;
        }
    }

    return simd_float_reference(c, a, b, op, now);
}
