#include "region_kills.h"
#include "game_frame.h"
#include "../process/control.h"
#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sacred {
namespace {
// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t network_cell = 0x0182ebec;        // low byte set in a network game
constexpr uint32_t render_thread_flags = 0x00ad6ef4; // bit 0 once the in-game loop runs
constexpr uint32_t local_hero = 0x00603e30;          // thiscall (object manager) -> cCreature*

// cStatsManager::Instance() (0x425290, cdecl () -> 0xaa5598): made on first use, and then it sets every region's
// count to the region's total. cEngine's destructor (0x60d605) destroys it, so leaving for the main menu makes the
// next use start over; the region table itself is static.
constexpr uint32_t stats_instance = 0x00425290;
// The region table: 32 rows of 0x40 bytes, filled from Balance's "regionkill" lines (initRegionKill 0x425330) at
// start-up. Unused rows have no total.
constexpr uint32_t region_table = 0x00aaad28, row_size = 0x40, row_count = 32;
// A row's fields: the region's total, the announcement flag (byte; set by the kill countdown 0x423cb0 when the count
// first falls below 1000, which posts UI_REGION_FINALBATTLE or UI_REGION_ANCARIA), the count left, the region index
// (byte).
constexpr uint32_t row_total = 0x30, row_announced = 0x34, row_remaining = 0x38, row_region = 0x3c;

// cCreature fields.
constexpr uint32_t object_id = 0x0c, object_class = 0x10, creature_experience = 0x3b4;

const Signature cdecl0{Convention::Cdecl, ReturnChannel::Eax, {}, ""};
const Signature thiscall1{Convention::Thiscall, ReturnChannel::Eax, {{4}}, ""};

uint8_t load8(Memory& memory, uint32_t address) {
    uint8_t value = 0;
    memory.read(address, &value, 1);
    return value;
}

void store8(Memory& memory, uint32_t address, uint8_t value) {
    memory.write(address, &value, 1);
}

std::vector<RegionKills::Row> read_table(Memory& memory) {
    std::vector<RegionKills::Row> rows;
    for (uint32_t i = 0; i < row_count; ++i) {
        const uint32_t at = region_table + i * row_size;
        RegionKills::Row row;
        row.row = i;
        row.total = memory.load32(at + row_total);
        if (!row.total) {
            continue;
        }

        row.region = load8(memory, at + row_region);
        row.remaining = memory.load32(at + row_remaining);
        row.announced = load8(memory, at + row_announced) ? 1 : 0;
        rows.push_back(row);
    }

    return rows;
}

std::string describe(const std::vector<RegionKills::Row>& rows) {
    std::string text;
    for (const auto& row : rows) {
        text += ' ' + std::to_string(row.region) + '=' + std::to_string(row.remaining) + '/' +
                std::to_string(row.total) + (row.announced ? "*" : "");
    }

    return text;
}
}

std::string RegionKills::format(uint32_t hero_class, uint32_t experience, const std::vector<Row>& rows) {
    std::ostringstream out;
    out << "REGION_KILLS 1 " << hero_class << ' ' << experience << ' ' << rows.size() << '\n';
    for (const auto& row : rows) {
        out << row.row << ' ' << row.region << ' ' << row.total << ' ' << row.remaining << ' ' << row.announced
            << '\n';
    }

    return out.str();
}

bool RegionKills::parse(const std::string& text, uint32_t& hero_class, uint32_t& experience, std::vector<Row>& rows) {
    std::istringstream in(text);
    std::string magic;
    int version = 0;
    size_t count = 0;
    if (!(in >> magic >> version >> hero_class >> experience >> count) || magic != "REGION_KILLS" || version != 1 ||
        count > row_count) {
        return false;
    }

    std::vector<Row> parsed(count);
    for (Row& row : parsed) {
        if (!(in >> row.row >> row.region >> row.total >> row.remaining >> row.announced) || row.row >= row_count ||
            row.announced > 1) {
            return false;
        }
    }

    rows = std::move(parsed);
    return true;
}

std::vector<RegionKills::Row> RegionKills::restore(const std::vector<Row>& current, const std::vector<Row>& stored) {
    std::vector<Row> rows;
    for (Row row : current) {
        row.remaining = row.total;
        row.announced = 0;
        for (const Row& kept : stored) {
            if (kept.row == row.row && kept.region == row.region && kept.total == row.total) {
                // As saved, also a count below 1000 that was not announced (a count set by a network host): the next
                // kill then announces it, as it would have in the session that saved it. An announced row stays
                // announced, so the announcement and its quest never come twice.
                row.remaining = std::min(kept.remaining, row.total);
                row.announced = kept.announced;
                break;
            }
        }

        rows.push_back(row);
    }

    return rows;
}

RegionKills::RegionKills(std::function<void(const std::string&)> log, Options options)
    : log_(std::move(log)), options_(std::move(options)) {}

void RegionKills::note(const std::string& line) {
    if (options_.trace && line != last_note_) {
        last_note_ = line;
        log_("REGION_KILLS_TRACE " + line);
    }
}

void RegionKills::file_opened(const std::string& path, bool write) {
    const std::string slot = save_slot(path);
    if (slot.empty()) {
        return;
    }

    if (write) {
        store(slot);
    } else {
        pending_ = slot;
    }
}

void RegionKills::store(const std::string& slot) {
    if (broken_ || options_.save_dir.empty() || !hero_) {
        return;
    }

    try {
        Memory& memory = active_control().memory;
        if (memory.load32(network_cell) & 0xff) {
            return;
        }

        // The save holds the hero as it is now: the experience of the last tick may lag a kill behind.
        try {
            hero_class_ = memory.load32(hero_ + object_class);
            hero_experience_ = memory.load32(hero_ + creature_experience);
        } catch (const std::exception&) {
            // The hero object is gone already: the values of the last tick.
        }

        const std::vector<Row> rows = read_table(memory);
        const std::string file = options_.save_dir + "/" + slot + ".regionkills";
        std::ofstream out(file, std::ios::trunc);
        out << format(hero_class_, hero_experience_, rows);
        if (!out) {
            log_("REGION_KILLS could not write " + file);
            return;
        }

        slot_ = slot;
        note("saved " + slot + describe(rows));
    } catch (const std::exception& error) {
        broken_ = true;
        log_(std::string("REGION_KILLS_DISABLED ") + error.what());
    }
}

void RegionKills::present(Control& control) {
    if (broken_) {
        return;
    }

    try {
        Memory& memory = control.memory;
        if (!(memory.load32(render_thread_flags) & 1) || !main_loop_present(control)) {
            return;
        }

        tick(control);
    } catch (const std::exception& error) {
        broken_ = true;
        log_(std::string("REGION_KILLS_DISABLED ") + error.what());
    }
}

void RegionKills::tick(Control& control) {
    Memory& memory = control.memory;
    if (memory.load32(network_cell) & 0xff) {
        note("network game");
        pending_.clear();
        return;
    }

    const uint32_t manager = memory.load32(object_manager_cell);
    const uint32_t hero = manager ? uint32_t(control.invoke(local_hero, thiscall1, {manager}).integer) : 0;
    if (!hero) {
        note("no hero");
        return;
    }

    // A new world (a new game or a loaded save) makes a new hero object. Its counts are the ones of the save the game
    // read last, if that save holds this very hero.
    const uint32_t hero_id = memory.load32(hero + object_id);
    if (hero == hero_ && hero_id == hero_id_) {
        return;
    }

    hero_ = hero;
    hero_id_ = hero_id;
    hero_class_ = memory.load32(hero + object_class);
    hero_experience_ = memory.load32(hero + creature_experience);
    slot_ = pending_;
    pending_.clear();
    apply(control);
}

void RegionKills::apply(Control& control) {
    Memory& memory = control.memory;
    // Make the stats manager now if the game has not: making it later would set every count back to its total.
    control.invoke(stats_instance, cdecl0, {});
    const std::vector<Row> current = read_table(memory);
    std::vector<Row> stored;
    std::string why = "new game";
    if (!slot_.empty()) {
        const std::string file = options_.save_dir + "/" + slot_ + ".regionkills";
        std::ifstream in(file);
        std::ostringstream text;
        text << in.rdbuf();
        uint32_t hero_class = 0, experience = 0;
        if (!in.is_open()) {
            why = slot_ + " has no counts";
        } else if (!parse(text.str(), hero_class, experience, stored)) {
            stored.clear();
            why = slot_ + " unreadable";
            log_("REGION_KILLS ignored " + file + ": not a counts file");
        } else if (hero_class != hero_class_ || experience != hero_experience_) {
            // The save holds the hero with this very experience: anything else is another hero (or the file is
            // stale, from a save written while the option was off).
            stored.clear();
            why = slot_ + " counts of another hero";
        } else {
            why = slot_;
        }
    }

    const std::vector<Row> rows = restore(current, stored);
    for (const Row& row : rows) {
        const uint32_t at = region_table + row.row * row_size;
        memory.store32(at + row_remaining, row.remaining);
        store8(memory, at + row_announced, uint8_t(row.announced));
    }

    const std::string line = (stored.empty() ? "started over (" + why + ")" : "loaded " + why) + describe(rows);
    if (stored.empty()) {
        note(line);
    } else {
        log_("REGION_KILLS " + line);
    }
}
}
