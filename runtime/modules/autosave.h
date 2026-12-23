#pragma once
// Opt-in autosave (Settings.cfg AUTOSAVE_MINUTES : 10, or SACRED_AUTOSAVE_MINUTES=10, which wins; 1..120): saves the
// game after that many minutes of play since the last save of any kind, or since the world was loaded. It waits while
// an enemy is on the screen, a window or a dialog is open, a cinematic plays or the game itself would refuse its quick
// save. Single player only.
//
// The save is the game's own quick save (F9) with another slot and name. It goes to three slots in turn, the oldest
// first: GAME99, GAME98 and GAME97, far from the numbers the save window gives out (the lowest free one from 1).
// GAMExx.autosave beside each remembers the file it wrote; a save that is not that file any more (the player saved
// over it, or put another one there) is the player's and is never written again: the next lower number is used.
#include "gamepad_ui.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sacred {
class Control;

class Autosave {
public:
    struct Options {
        uint64_t interval_ns = 0; // play time between saves
        std::string save_dir;     // <profile>/SAVE
    };

    // The minutes of an AUTOSAVE_MINUTES value: 1..120; 0 for anything else.
    static int minutes(const std::string& value);
    // The slot (1..99) the next autosave goes to: a free one of the three, else the oldest; 0 when none is left.
    static int next_slot(const std::string& save_dir);
    // Remembers SAVE/GAMExx.PAK as written by the autosave.
    static bool mark(const std::string& save_dir, int slot);

    Autosave(std::function<void(const std::string&)> log, Options options);
    // At every present of the primary surface, on the guest thread that presents.
    void present(Control& control);
    // The game opened a file (CreateFileA), on the guest thread.
    void file_opened(const std::string& path, bool write);

private:
    void tick(Control& control);
    const char* refusal(Control& control, uint32_t ui, uint32_t engine); // why not now; nullptr: save
    bool enemy_on_screen(Control& control, uint32_t engine, uint32_t manager, uint32_t hero);
    void request(Control& control, uint32_t engine);
    void finish(Control& control, uint32_t engine);
    void note(const std::string& line);

    std::function<void(const std::string&)> log_;
    Options options_;
    bool broken_ = false;
    uint64_t played_ns_ = 0, last_ns_ = 0, request_ns_ = 0, check_ns_ = 0;
    uint32_t hero_ = 0, hero_id_ = 0; // the hero at the last tick (a load makes a new one)
    bool written_ = false;            // the game opened the requested slot for writing
    int slot_ = 0;                    // the save asked for and not finished yet
    uint32_t kept_slot_ = 0;          // the engine's save fields before the request
    std::vector<uint8_t> kept_name_;
    std::string last_note_;
    GamepadUi ui_;
};
}
