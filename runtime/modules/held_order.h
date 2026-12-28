#pragma once
// Part of FIX_BUGS: a move order given while the hero performs a combat art or a spell. The original throws it away,
// and a left button held since then does nothing until it is pressed again: the hero stands still. The generated code
// keeps the last such order (sacred_held_order in runtime/sacred/native.c); here it is given again as soon as the hero
// takes orders, unless that takes too long, a load came between or the hero died. Single player only.
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

namespace sacred {
class Control;

class HeldOrder {
public:
    explicit HeldOrder(std::function<void(const std::string&)> log);
    // At every present of the primary surface, on the guest thread that presents.
    void present(Control& control);

private:
    void tick(Control& control);

    std::function<void(const std::string&)> log_;
    uint32_t block_ = 0; // guest memory: the cOrder, the held flag, the hero
    uint32_t hero_id_ = 0;
    std::chrono::steady_clock::time_point last_tick_, held_since_;
    bool broken_ = false;
};
}
