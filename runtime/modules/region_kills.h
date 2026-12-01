#pragma once
// Opt-in region kill counters kept with the save game (Settings.cfg PERSIST_REGION_KILLS : 1, or
// SACRED_PERSIST_REGION_KILLS=1, which wins; =trace logs what it does).
//
// Each region of Ancaria and the Underworld counts down the enemies killed in it (Tab shows the count after the
// region's name); the first time a count falls below 1000 the game announces it and the region's "Clear the ...
// Region" quest appears. The game keeps the counts only in memory (cStatsManager's region table, 0xaaad28): they
// start over at the region's total (Balance) whenever the game is started or left for the main menu, and a save
// loaded during play keeps the counts of whatever was played before, even another hero's.
//
// With this option the counts go with the save game: when the game writes SAVE/GAMExx.PAK the table's counts and
// announced flags go into GAMExx.regionkills beside it, and once the world of a loaded save runs they are put back
// (a row whose region or total no longer matches the game's Balance starts over). A save without that file, another
// hero's file or a new game starts every region over, so no hero inherits another's counts. Single player only: in a
// network game the host owns the counts and nothing is read or written.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sacred {
class Control;

class RegionKills {
public:
    struct Options {
        bool trace = false;   // a log line for every decision
        std::string save_dir; // <profile>/SAVE
    };

    // One row of the game's region table, as the file keeps it.
    struct Row {
        uint32_t row = 0;       // index in the table
        uint32_t region = 0;    // +0x3c
        uint32_t total = 0;     // +0x30
        uint32_t remaining = 0; // +0x38
        uint32_t announced = 0; // +0x34: the below-1000 announcement was made
    };

    // The file's text, and back (false for anything that is not a version 1 file).
    static std::string format(uint32_t hero_class, uint32_t experience, const std::vector<Row>& rows);
    static bool parse(const std::string& text, uint32_t& hero_class, uint32_t& experience, std::vector<Row>& rows);
    // The rows to put into a table whose rows are `current` (their totals and regions as the game loaded them) from
    // the rows of a file (`stored`, empty when there is none): a stored row counts when its row, region and total are
    // the current ones; every other row starts over (remaining = total, not announced).
    static std::vector<Row> restore(const std::vector<Row>& current, const std::vector<Row>& stored);

    RegionKills(std::function<void(const std::string&)> log, Options options);
    // At every present of the primary surface, on the guest thread that presents.
    void present(Control& control);
    // The game opened a file (CreateFileA), on the guest thread: the save it writes or reads.
    void file_opened(const std::string& path, bool write);

private:
    void tick(Control& control);
    void apply(Control& control);
    void store(const std::string& slot);
    void note(const std::string& line);

    std::function<void(const std::string&)> log_;
    Options options_;
    bool broken_ = false;
    uint32_t hero_ = 0, hero_id_ = 0;               // the hero at the last tick (a load makes a new one)
    uint32_t hero_class_ = 0, hero_experience_ = 0; // what a file is checked against
    std::string slot_;                              // GAMExx of the save in play, empty for a new game
    std::string pending_;                           // the save last opened for reading, adopted by the next world
    std::string last_note_;
};
}
