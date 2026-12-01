#pragma once
// Opt-in town portal (Settings.cfg TOWN_PORTAL : 1, or SACRED_TOWN_PORTAL=1, which wins; =trace logs what it does):
// a key (TOWN_PORTAL_KEY, F7 unless set) remembers where the hero stands and sends the hero to the spot where the
// nearest town teleporter the hero has already opened puts it. Both ways the hero travels as the Battlemage's Teleport
// moves its caster: that spell's leaving effect (with its sound) wraps the hero and moves it. While
// a portal is stored, the teleporters' list (Ancaria and Underworld) has one more row, "Your portal": picking it brings
// the hero back to the remembered place and uses the portal up. Casting again replaces the portal; Shift and the key
// remove it. Single player only: a network game keeps the original behaviour.
//
// The list's row is row 13, the one a network game shows for the Isle: the generated code of the list's drawing,
// its hit-test and its pick (tools/lift/generate.py NATIVE_STEPS, NATIVE_JUMPS[0x720e3b]) reads four guest words
// this class writes (the row's switch and text, the feature's switch) and reads back (the row picked). The keys go
// through the window host's input observer and never reach the game.
//
// The portal is kept per save game: when the game writes SAVE/GAMExx.PAK the portal goes into GAMExx.portal beside
// it (or that file is removed), and the portal of the save the game loads is read back once the world runs again.
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace sacred {
class Control;
struct HostEvent;

// The Windows virtual key of a TOWN_PORTAL_KEY value: F1..F12 (no letters or digits: they are typed into the game's
// text fields, a save's name); 0 for anything else.
int town_portal_key(const std::string& name);

class TownPortal {
public:
    struct Options {
        bool trace = false;   // a log line for every decision
        bool survey = false;  // capture the teleporters' destinations (SACRED_TOWN_PORTAL=survey; see the .cpp)
        int key = 118;        // F7 (F8/F9 are the game's quick load/save, macOS takes F10/F11)
        std::string language; // Settings.cfg LANGUAGE: the row's text
        std::string save_dir; // <profile>/SAVE
    };

    TownPortal(std::function<void(const std::string&)> log, Options options);
    // Window host thread: the key (with or without Shift). True for the key's own presses and releases, which the
    // game then never sees.
    bool input(const HostEvent& event);
    // At every present of the primary surface, on the guest thread that presents.
    void present(Control& control);
    // The game opened a file (CreateFileA), on the guest thread: the save it writes or reads.
    void file_opened(const std::string& path, bool write);

    struct Place {
        int32_t x = 0, y = 0; // world cell
        uint32_t layer = 0;
    };

private:
    void tick(Control& control);
    void cast(Control& control, uint32_t hero);
    void back(Control& control, uint32_t hero);
    void survey(Control& control, uint32_t hero);
    void set_row(Control& control);
    Place cell(Control& control, uint32_t hero);
    void arrival(const Place& to);
    void note(const std::string& line);
    void store(const std::string& slot);
    void load(const std::string& slot);

    std::function<void(const std::string&)> log_;
    Options options_;
    std::atomic<int> request_{0}; // 1 cast, 2 remove
    bool shift_ = false;          // window host thread only
    bool broken_ = false;
    bool stored_ = false;
    Place place_;
    uint32_t scratch_ = 0; // guest scratch: coordinates, the kernel event, the row's text
    uint32_t text_ = 0;
    uint32_t effect_event_ = 0;                     // guest scratch for the effects' cEventFX
    uint32_t hero_ = 0, hero_id_ = 0;               // the hero at the last tick (a load makes a new one)
    uint32_t hero_class_ = 0, hero_experience_ = 0; // what a portal file is checked against
    bool row_ = false;
    std::string slot_;    // GAMExx of the save in play, empty for a new game
    std::string pending_; // the save last opened for reading, adopted by the next world
    std::string last_note_;
    Place to_; // where the leaving effect is taking the hero, while arriving_
    bool arriving_ = false;
    uint64_t arrive_by_ns_ = 0;
    int survey_step_ = -1;
    unsigned survey_wait_ = 0;
};
}
