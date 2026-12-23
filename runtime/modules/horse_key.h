#pragma once
// Opt-in horse key (Settings.cfg HORSE_KEY : G, or SACRED_HORSE_KEY=G, which wins; a letter or F1..F12): does what a
// left click on the horseshoe under the hero's portrait does. Next to the horse the hero mounts or dismounts, from
// farther away the hero calls it. Nothing happens without a horse, in menus and dialogs, and while text is typed.
//
// The key is only watched, never taken from the game: a letter still types into a save's name.
#include "gamepad_ui.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace sacred {
class Control;
struct HostEvent;

// The Windows virtual key of a HORSE_KEY value: A..Z or F1..F12; 0 for anything else.
int horse_key(const std::string& name);

class HorseKey {
public:
    HorseKey(std::function<void(const std::string&)> log, int key);
    // Window host thread.
    void input(const HostEvent& event);
    // At every present of the primary surface, on the guest thread that presents.
    void present(Control& control);

private:
    void act(Control& control);
    bool world_takes_keys(Control& control, uint32_t ui);

    std::function<void(const std::string&)> log_;
    int key_;
    std::atomic<bool> request_{false};
    bool broken_ = false;
    GamepadUi ui_;
    uint32_t order_ = 0; // guest scratch: the cOrder
};
}
