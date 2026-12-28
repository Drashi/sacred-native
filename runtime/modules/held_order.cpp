#include "held_order.h"
#include "game_frame.h"
#include "../process/control.h"
#include "../../platform/window_host.h"
#include <chrono>
#include <exception>

namespace sacred {
namespace {
// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t engine_cell = 0x00ad6ef8;         // cEngine*
constexpr uint32_t network_cell = 0x0182ebec;        // low byte set in a network game
constexpr uint32_t render_thread_flags = 0x00ad6ef4; // bit 0 once the in-game loop runs
constexpr uint32_t local_hero = 0x00603e30;          // thiscall (object manager) -> cCreature*
constexpr uint32_t send_order = 0x00617030;          // thiscall (engine, cCreature*, cOrder*)
constexpr uint32_t object_id = 0x0c, creature_state = 0xfc, creature_flags = 0x200, creature_busy = 0x10;

constexpr uint32_t block_word = 0x01831ff0; // HELD_ORDER of tools/lift/generate.py
constexpr uint32_t block_held = 0x44, block_hero = 0x48, block_size = 0x4c;

constexpr uint32_t dead = 9;
// An art keeps the hero busy for about a second; a pause between two frames this long is a load, not play.
constexpr std::chrono::milliseconds longest_wait{3000}, longest_frame{500};

const Signature thiscall1{Convention::Thiscall, ReturnChannel::Eax, {{4}}, ""};
const Signature thiscall3{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}}, ""};
}

HeldOrder::HeldOrder(std::function<void(const std::string&)> log) : log_(std::move(log)) {
}

void HeldOrder::present(Control& control) {
    if (broken_) {
        return;
    }

    try {
        if ((control.memory.load32(render_thread_flags) & 1) && main_loop_present(control)) {
            tick(control);
        }
    } catch (const HostStopped&) {
        throw;
    } catch (const std::exception& error) {
        broken_ = true;
        control.memory.store32(block_word, 0);
        log_(std::string("HELD_ORDER_DISABLED ") + error.what());
    }
}

void HeldOrder::tick(Control& control) {
    Memory& memory = control.memory;
    const uint32_t manager = memory.load32(object_manager_cell), engine = memory.load32(engine_cell);
    const bool network = memory.load32(network_cell) & 0xff;
    const uint32_t hero =
        manager && engine && !network ? uint32_t(control.invoke(local_hero, thiscall1, {manager}).integer) : 0;
    if (!hero) {
        memory.store32(block_word, 0);
        return;
    }

    if (!block_) {
        block_ = control.heap.allocate(block_size);
        memory.store32(block_ + block_hero, 0);
    }

    const auto now = std::chrono::steady_clock::now();
    const bool interrupted = now - last_tick_ > longest_frame;
    last_tick_ = now;
    const uint32_t id = memory.load32(hero + object_id);
    if (!memory.load32(block_word) || memory.load32(block_ + block_hero) != hero || id != hero_id_) {
        memory.store32(block_ + block_held, 0); // of another hero, or of the world before a load
        memory.store32(block_ + block_hero, hero);
        hero_id_ = id;
        memory.store32(block_word, block_);
        return;
    }

    if (!memory.load32(block_ + block_held)) {
        held_since_ = now;
    } else if (interrupted || now - held_since_ > longest_wait ||
               (memory.load32(hero + creature_state) & 0xffff) == dead) {
        memory.store32(block_ + block_held, 0);
    } else if (!(memory.load32(hero + creature_flags) & creature_busy)) {
        memory.store32(block_ + block_held, 0);
        control.invoke(send_order, thiscall3, {engine, hero, block_});
    }
}
}
