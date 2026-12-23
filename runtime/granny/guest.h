#pragma once
#include "../process/control.h"
#include <cstdint>
#include <initializer_list>

// Guest memory and guest calls for the host side of granny.dll's animation update (threads.cpp, poses.cpp).
namespace sacred::granny {
constexpr uint32_t bone_stride = 0x12c; // a bone record; +0xac its local matrix, +0xec its world matrix
constexpr uint32_t frame_counter = 0x1006dc54u;

inline uint32_t rd32(Memory& m, uint32_t a) {
    return m.load32(a);
}

inline uint16_t rd16(Memory& m, uint32_t a) {
    uint16_t v;
    m.read(a, &v, 2);
    return v;
}

inline uint8_t rd8(Memory& m, uint32_t a) {
    uint8_t v;
    m.read(a, &v, 1);
    return v;
}

inline double rdf64(Memory& m, uint32_t a) {
    double v;
    m.read(a, &v, 8);
    return v;
}

// Calls the guest function `target` (thiscall, `args` on the stack) from `base_esp` on k, with the return address
// the original's call has, and returns EAX.
inline uint32_t call(Control& k, uint32_t base_esp, uint32_t target, uint32_t ret, uint32_t ecx,
                     std::initializer_list<uint32_t> args) {
    uint32_t esp = base_esp - 4 * uint32_t(args.size());
    uint32_t at = esp;
    for (uint32_t a : args) {
        k.memory.store32(at, a);
        at += 4;
    }

    esp -= 4;
    k.memory.store32(esp, ret);
    k.cpu.r[R_ESP] = esp;
    k.cpu.r[R_ECX] = ecx;
    k.cpu.eip = target;
    if (!k.run_call()) {
        throw GuestFault("granny update: non-local transfer out of an iteration");
    }

    k.memory.store32(esp, ret); // run_call leaves its sentinel in the slot
    if (k.cpu.r[R_ESP] != base_esp) {
        throw GuestFault("granny update: an iteration left ESP unbalanced");
    }

    return k.cpu.r[R_EAX];
}
}
