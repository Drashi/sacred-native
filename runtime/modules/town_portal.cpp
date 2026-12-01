#include "town_portal.h"
#include "game_frame.h"
#include "../process/control.h"
#include "../cpu/x87.h"
#include "../../platform/window_host.h"
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <vector>

namespace sacred {
namespace {
// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t network_cell = 0x0182ebec;        // low byte set in a network game
constexpr uint32_t render_thread_flags = 0x00ad6ef4; // bit 0 once the in-game loop runs

constexpr uint32_t local_hero = 0x00603e30;           // thiscall (object manager) -> cCreature*
constexpr uint32_t cell_coordinate = 0x006224e0;      // thiscall (coordinate*, position*): world position -> cell
constexpr uint32_t kernel_instance = 0x00808e50;      // cdecl () -> cKernel*
constexpr uint32_t kernel_receive = 0x008092f0;       // thiscall (kernel, event*, target, 0)
constexpr uint32_t create_by_type = 0x005fba40;       // thiscall (object manager, type, position*, ref, 0, 0) -> ref
constexpr uint32_t object_data = 0x005fe000;          // thiscall (object manager, ref) -> cObject*
constexpr uint32_t effect_ground_height = 0x00449950; // thiscall (object, position*) -> float (st0)
constexpr uint32_t world_to_render = 0x006239c0;      // cdecl (float out[3], const float in[3])

// The guest words the generated portal list reads and writes (tools/lift/generate.py TOWN_PORTAL_*).
constexpr uint32_t row_word = 0x01831fc0, text_word = 0x01831fc4, pick_word = 0x01831fc8, on_word = 0x01831fcc;

// The event the portal list sends when a teleporter is picked (busy_dialog_react 0x720a80, case 4): vtable, type
// 0x16, the row (Ancaria 0..12, Underworld 14 + row), for the kernel's target 2; 0x24 bytes, the rest zero.
constexpr uint32_t portal_event_vtable = 0x00890b38, portal_event_type = 0x16, portal_event_size = 0x24;

// The leaving effect of the Battlemage's Teleport (creature_release_spell 0x522480), which moves the caster.
constexpr uint32_t fx_teleport_out = 0x306;
constexpr uint32_t fx_kind_out = 2; // cEventFX +4 as the spell sends it
constexpr uint32_t fx_event_vtable = 0x008909b4, fx_event_size = 0x7c, fx_scratch_size = fx_event_size + 48;
constexpr float cell_size = 53.66563f; // world position units per cell (0x890dc0)
// The effect's speed: at 1 (the spell's own pace for a short hop) the leaving effect takes three seconds to move the
// hero; at 2 a second and a half.
constexpr float effect_speed = 2.0f;

// cCreature fields.
constexpr uint32_t object_id = 0x0c, object_class = 0x10, object_position = 0x18, creature_experience = 0x3b4,
                   creature_portals = 0x578, creature_hp = 0x4d8;

// Where each town teleporter of the list sends the hero: the row the list sends (Ancaria 0..12, Underworld 14..20)
// and the world cell and layer creature_teleport (0x54d9d0) is called with when the teleporter's script runs
// (script_cmd_teleport 0x491d40). Captured with SACRED_TOWN_PORTAL=survey (TownPortal::survey): every row sent once
// with all of them unlocked, the hero's cell read once the hero stood again.
struct Teleporter {
    int row;
    TownPortal::Place place;
};
constexpr Teleporter teleporters[] = {
    {0, {3357, 2459, 0}},  {1, {2642, 3057, 0}},  {2, {1343, 2239, 0}},  {3, {2383, 4160, 0}},  {4, {1393, 2832, 0}},
    {5, {1860, 3496, 0}},  {6, {3500, 3590, 0}},  {7, {2455, 2010, 0}},  {8, {1395, 1508, 0}},  {9, {3132, 2220, 0}},
    {10, {3291, 1397, 0}}, {11, {4062, 2508, 0}}, {12, {4625, 2489, 0}}, {14, {1778, 1463, 0}}, {15, {1027, 996, 0}},
    {16, {578, 904, 0}},   {17, {3189, 4534, 0}}, {18, {2098, 552, 0}},  {19, {1234, 263, 0}},  {20, {142, 2257, 0}},
};

const Signature cdecl0{Convention::Cdecl, ReturnChannel::Eax, {}, ""};
const Signature cdecl2{Convention::Cdecl, ReturnChannel::Eax, {{4}, {4}}, ""};
const Signature thiscall2_st0{Convention::Thiscall, ReturnChannel::St0, {{4}, {4}}, ""};
const Signature thiscall1{Convention::Thiscall, ReturnChannel::Eax, {{4}}, ""};
const Signature thiscall2{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}}, ""};
const Signature thiscall4{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}}, ""};
const Signature thiscall6{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}, {4}}, ""};

uint64_t now_ns() {
    return uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

uint32_t call(Control& control, uint32_t target, const Signature& signature, const std::vector<uint64_t>& args) {
    return uint32_t(control.invoke(target, signature, args).integer);
}

// Sends `row` the way the teleporters' list sends a pick: the teleporter's own script then moves the hero, whether
// or not the hero stands at a teleporter (the survey). `event` is guest scratch of portal_event_size bytes.
void send_portal_event(Control& control, uint32_t event, uint32_t row) {
    Memory& memory = control.memory;
    for (uint32_t offset = 0; offset < portal_event_size; offset += 4) {
        memory.store32(event + offset, 0);
    }

    memory.store32(event, portal_event_vtable);
    memory.store32(event + 4, portal_event_type);
    memory.store32(event + 8, row);
    const uint32_t kernel = call(control, kernel_instance, cdecl0, {});
    call(control, kernel_receive, thiscall4, {kernel, event, 2, 0});
}

// The Battlemage's Teleport (creature_release_spell 0x522480, its branch at 0x522a98) starts two effect objects,
// each with a cEventFX (0x7c bytes, cEventFX::cEventFX 0x41e1d0) its cObjectFX::handleEvent (0x5a3840) takes, which
// also plays the effect type's sound:
//
// * the leaving one (TYPE_FX_TELEPORT_OUT, kind 2) on the caster, which it wraps; when its first phase ends its
//   particle system (0x771410) sends the caster (event +8) a move to event +0x10, in order with the caster's own walk
//   orders (a creature_teleport called from the host lands before a walk order the player gave a moment earlier,
//   which then puts the hero back where it stood);
// * the arriving one (TYPE_FX_TELEPORT_IN, kind 3). The town portal leaves it out: started with the leaving one it
//   showed nothing, started at the landing it drew the leaving one's column again a second later on the hero and
//   followed it, without a creature at +8 it drew nothing, and at a faster pace it moved the hero back.
//
// Event +0x10 a position (u16 sector, x, y, u8 layer), +0x20 a point in render space (the position's x and y and the
// ground's height there, world_point_to_render_space), +0x2c the effect's speed (its particle system multiplies the
// frame time by it: 0 holds it still). `scratch` is guest memory of fx_scratch_size bytes.
//
// The leaving effect on the creature, which then moves it to `destination`.
void teleport_effects(Control& control, uint32_t creature, const TownPortal::Place& destination, uint32_t scratch) {
    Memory& memory = control.memory;
    const uint32_t manager = memory.load32(object_manager_cell);
    const uint32_t event = scratch, there = scratch + fx_event_size, point = there + 16, world = point + 12;
    const uint32_t at = creature + 0x18;
    const uint32_t ref = call(control, create_by_type, thiscall6, {manager, fx_teleport_out, at, 0, 0, 0});
    const uint32_t effect = ref ? call(control, object_data, thiscall2, {manager, ref}) : 0;
    if (!effect) {
        return;
    }

    memory.store32(there, 0); // sector 0: a world position, as creature_teleport builds it
    memory.store32(there + 4, uint32_t(int32_t((float(destination.x) + 0.5f) * cell_size)));
    memory.store32(there + 8, uint32_t(int32_t((float(destination.y) + 0.5f) * cell_size)));
    memory.store32(there + 12, destination.layer & 0xff);
    const double height = ::x87_to_double(control.invoke(effect_ground_height, thiscall2_st0, {creature, at}).floating);
    const float xyz[3] = {float(int32_t(memory.load32(at + 4))), float(int32_t(memory.load32(at + 8))), float(height)};
    memory.write(world, xyz, sizeof xyz);
    call(control, world_to_render, cdecl2, {point, world});
    for (uint32_t offset = 0; offset < fx_event_size; offset += 4) {
        memory.store32(event + offset, 0);
    }

    memory.store32(event, fx_event_vtable);
    memory.store32(event + 4, fx_kind_out);
    memory.store32(event + 8, memory.load32(creature + object_id));
    for (uint32_t i = 0; i < 16; i += 4) {
        memory.store32(event + 0x10 + i, memory.load32(there + i));
    }

    for (uint32_t i = 0; i < 12; i += 4) {
        memory.store32(event + 0x20 + i, memory.load32(point + i));
    }

    const float speed = effect_speed;
    memory.write(event + 0x2c, &speed, 4);
    call(control, memory.load32(memory.load32(effect) + 0x18), thiscall2, {effect, event});
}

// "Your portal" in the game's language (Settings.cfg LANGUAGE), Latin-1 (each byte is its Unicode code point).
std::string row_text(const std::string& language) {
    const std::string code = language.substr(0, 2);
    if (code == "PL" || code == "pl") {
        return "Tw\xf3j portal";
    }

    if (code == "DE" || code == "de") {
        return "Dein Portal";
    }

    return "Your portal";
}

// SAVE/GAMExx.PAK -> GAMExx (upper case), anything else -> empty.
std::string save_slot(const std::string& path) {
    const std::filesystem::path file(path);
    std::string name = file.filename().string(), parent = file.parent_path().filename().string();
    for (std::string* text : {&name, &parent}) {
        for (char& c : *text) {
            c = char(std::toupper(static_cast<unsigned char>(c)));
        }
    }

    if (parent != "SAVE" || name.size() != 10 || name.compare(0, 4, "GAME") || name.compare(6, 4, ".PAK")) {
        return {};
    }

    return name.substr(0, 6);
}
}

int town_portal_key(const std::string& name) {
    if (name.empty()) {
        return 118;
    }

    std::string key;
    for (const char c : name) {
        if (c != ' ' && c != '\t' && c != '\r') {
            key += char(std::toupper(static_cast<unsigned char>(c)));
        }
    }

    const std::string digits = key.size() >= 2 && key[0] == 'F' ? key.substr(1) : std::string();
    if (digits.empty() || digits.size() > 2 || digits.find_first_not_of("0123456789") != std::string::npos) {
        return 0;
    }

    const int n = std::stoi(digits);
    return n >= 1 && n <= 12 ? 111 + n : 0;
}

TownPortal::TownPortal(std::function<void(const std::string&)> log, Options options)
    : log_(std::move(log)), options_(std::move(options)) {
}

void TownPortal::note(const std::string& line) {
    if (options_.trace && line != last_note_) {
        last_note_ = line;
        log_("TOWN_PORTAL_TRACE " + line);
    }
}

bool TownPortal::input(const HostEvent& event) {
    if (event.kind == HostEventKind::FocusLost) {
        shift_ = false;
        return false;
    }

    const bool down = event.kind == HostEventKind::KeyDown;
    if (!down && event.kind != HostEventKind::KeyUp) {
        return false;
    }

    if (event.value == 16) {
        shift_ = down;
        return false;
    }

    if (event.value != options_.key) {
        return false;
    }

    if (down && !event.y) { // y: key repeat
        request_.store(shift_ ? 2 : 1);
    }

    return true;
}

void TownPortal::file_opened(const std::string& path, bool write) {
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

void TownPortal::store(const std::string& slot) {
    if (options_.save_dir.empty()) {
        return;
    }

    // The game writes the save of the hero in play: the portal goes with it.
    const std::string file = options_.save_dir + "/" + slot + ".portal";
    std::error_code error;
    if (!stored_ || !hero_) {
        std::filesystem::remove(file, error);
        slot_ = slot;
        note("saved " + slot + " without a portal");
        return;
    }

    std::ofstream out(file, std::ios::trunc);
    out << "TOWN_PORTAL 1 " << hero_class_ << ' ' << hero_experience_ << ' ' << place_.x << ' ' << place_.y << ' '
        << place_.layer << '\n';
    slot_ = slot;
    note("saved " + slot + " with the portal");
}

void TownPortal::load(const std::string& slot) {
    stored_ = false;
    std::ifstream in(options_.save_dir + "/" + slot + ".portal");
    std::string magic;
    int version = 0;
    uint32_t hero_class = 0, experience = 0;
    Place place;
    if (!(in >> magic >> version >> hero_class >> experience >> place.x >> place.y >> place.layer) ||
        magic != "TOWN_PORTAL" || version != 1) {
        note("loaded " + slot + ": no portal");
        return;
    }

    // The save holds the hero with this very experience: anything else is another hero (or the file is stale).
    if (hero_class != hero_class_ || experience != hero_experience_) {
        note("loaded " + slot + ": the portal belongs to another hero");
        return;
    }

    place_ = place;
    stored_ = true;
    log_("TOWN_PORTAL loaded " + slot + " cell=" + std::to_string(place.x) + "," + std::to_string(place.y) +
         " layer=" + std::to_string(place.layer));
}

void TownPortal::present(Control& control) {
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
        log_(std::string("TOWN_PORTAL_DISABLED ") + error.what());
    }
}

void TownPortal::set_row(Control& control) {
    Memory& memory = control.memory;
    const bool row = stored_ && !(memory.load32(network_cell) & 0xff);
    if (row && !text_) {
        const std::string text = row_text(options_.language);
        // text_by_id (0x672c90) gives the list a text's characters as the game keeps them: three words, the first,
        // the end and the capacity of an array of 16-bit characters (Unicode; no terminator counted).
        const uint32_t units = uint32_t(text.size());
        text_ = control.heap.allocate(16 + 2 * (units + 1));
        const uint32_t chars = text_ + 16;
        for (uint32_t i = 0; i <= units; ++i) {
            const uint16_t unit = i < units ? uint16_t(static_cast<unsigned char>(text[i])) : 0;
            memory.write(chars + 2 * i, &unit, 2);
        }

        memory.store32(text_, chars);
        memory.store32(text_ + 4, chars + 2 * units);
        memory.store32(text_ + 8, chars + 2 * units);
    }

    memory.store32(text_word, text_);
    memory.store32(row_word, row ? 1 : 0);
    memory.store32(on_word, (memory.load32(network_cell) & 0xff) ? 0 : 1);
    if (row != row_) {
        row_ = row;
        note(std::string("row ") + (row ? "shown" : "hidden"));
    }
}

void TownPortal::tick(Control& control) {
    Memory& memory = control.memory;
    const int request = request_.exchange(0);
    if (memory.load32(network_cell) & 0xff) {
        set_row(control);
        if (request) {
            log_("TOWN_PORTAL refused: network game");
        }

        return;
    }

    const uint32_t manager = memory.load32(object_manager_cell);
    const uint32_t hero = manager ? call(control, local_hero, thiscall1, {manager}) : 0;
    if (!hero) {
        note("no hero");
        return;
    }

    // A new world (a new game or a loaded save) makes a new hero object. Its portal is the one of the save the
    // game read last, if that save holds this very hero.
    const uint32_t hero_id = memory.load32(hero + object_id);
    if (hero != hero_ || hero_id != hero_id_) {
        hero_ = hero;
        hero_id_ = hero_id;
        hero_class_ = memory.load32(hero + object_class);
        hero_experience_ = memory.load32(hero + creature_experience);
        stored_ = false;
        slot_.clear();
        if (!pending_.empty()) {
            slot_ = pending_;
            load(slot_);
        }

        pending_.clear();
        note("world " + std::to_string(hero) + " slot " + (slot_.empty() ? "-" : slot_));
    }

    hero_class_ = memory.load32(hero + object_class);
    hero_experience_ = memory.load32(hero + creature_experience);
    if (!scratch_) {
        scratch_ = control.heap.allocate(64);
        effect_event_ = control.heap.allocate(fx_scratch_size);
    }

    if (options_.survey) {
        survey(control, hero);
        return;
    }

    if (arriving_) {
        // Keys wait while the hero is on its way (the leaving effect moves it after about a second and a half).
        const Place now = cell(control, hero);
        const int64_t dx = now.x - to_.x, dy = now.y - to_.y;
        if (dx * dx + dy * dy <= 9 && now.layer == to_.layer) {
            note("arrived");
            arriving_ = false;
        } else if (now_ns() > arrive_by_ns_) {
            note("no arrival seen");
            arriving_ = false;
        }
    }

    if (memory.load32(pick_word)) { // the list's row (13 or 27, + 1) was picked
        memory.store32(pick_word, 0);
        if (stored_ && !arriving_) {
            back(control, hero);
        }
    }

    if (arriving_) {
        // a jump on its way: keys wait for it
    } else if (request == 1) {
        cast(control, hero);
    } else if (request == 2) {
        stored_ = false;
        log_("TOWN_PORTAL removed");
    }

    set_row(control);
}

TownPortal::Place TownPortal::cell(Control& control, uint32_t hero) {
    Memory& memory = control.memory;
    call(control, cell_coordinate, thiscall2, {scratch_, hero + object_position});
    Place here;
    here.x = int32_t(memory.load32(scratch_ + 4));
    here.y = int32_t(memory.load32(scratch_ + 8));
    here.layer = memory.load32(scratch_ + 12) & 0xff;
    return here;
}

void TownPortal::arrival(const Place& to) {
    to_ = to;
    arriving_ = true;
    arrive_by_ns_ = now_ns() + 10'000'000'000ull;
}

void TownPortal::cast(Control& control, uint32_t hero) {
    Memory& memory = control.memory;
    if (int32_t(memory.load32(hero + creature_hp)) <= 0) {
        log_("TOWN_PORTAL refused: the hero is dead");
        return;
    }

    const Place here = cell(control, hero);

    // The nearest teleporter the hero has opened (the list's mask: bit = row).
    const uint32_t opened = memory.load32(hero + creature_portals);
    const Teleporter* best = nullptr;
    int64_t best_distance = std::numeric_limits<int64_t>::max();
    for (const Teleporter& teleporter : teleporters) {
        if (!(opened & (1u << teleporter.row))) {
            continue;
        }

        const int64_t dx = teleporter.place.x - here.x, dy = teleporter.place.y - here.y;
        if (dx * dx + dy * dy < best_distance) {
            best_distance = dx * dx + dy * dy;
            best = &teleporter;
        }
    }

    if (!best) {
        log_("TOWN_PORTAL refused: no teleporter opened yet (mask " + std::to_string(opened) + ")");
        return;
    }

    // The Battlemage's leaving effect moves the hero to the teleporter's destination (the cell its own script sends
    // the hero to), as the spell moves its caster: in order with the hero's walk orders.
    arrival(best->place);
    teleport_effects(control, hero, best->place, effect_event_);
    place_ = here;
    stored_ = true;
    log_("TOWN_PORTAL cast cell=" + std::to_string(here.x) + "," + std::to_string(here.y) + " layer=" +
         std::to_string(here.layer) + " teleporter=" + std::to_string(best->row) + " opened=" + std::to_string(opened));
}

void TownPortal::back(Control& control, uint32_t hero) {
    // The leaving effect moves the hero itself, as the spell moves its caster.
    arrival(place_);
    teleport_effects(control, hero, place_, effect_event_);
    log_("TOWN_PORTAL back cell=" + std::to_string(place_.x) + "," + std::to_string(place_.y) +
         " layer=" + std::to_string(place_.layer));
    stored_ = false;
}

// SACRED_TOWN_PORTAL=survey (a throwaway profile: it opens every teleporter of the hero): every row of both lists
// sent once, one every 300 presents; the hero's cell after each is that teleporter's destination (the table above).
void TownPortal::survey(Control& control, uint32_t hero) {
    Memory& memory = control.memory;
    if (survey_wait_ && --survey_wait_) {
        return;
    }

    call(control, cell_coordinate, thiscall2, {scratch_, hero + object_position});
    const int32_t x = int32_t(memory.load32(scratch_ + 4)), y = int32_t(memory.load32(scratch_ + 8));
    const uint32_t layer = memory.load32(scratch_ + 12) & 0xff;
    static const int rows[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 15, 16, 17, 18, 19, 20};
    constexpr int count = int(sizeof rows / sizeof rows[0]);
    std::ostringstream line;
    line << "TOWN_PORTAL_SURVEY row=" << (survey_step_ >= 0 && survey_step_ < count ? rows[survey_step_] : -1)
         << " cell=" << x << ',' << y << " layer=" << layer << " position=" << (memory.load32(hero + 0x18) & 0xffff)
         << ':' << int32_t(memory.load32(hero + 0x1c)) << ',' << int32_t(memory.load32(hero + 0x20)) << ':'
         << (memory.load32(hero + 0x24) & 0xff);
    log_(line.str());

    ++survey_step_;
    if (survey_step_ >= count) {
        if (survey_step_ == count) {
            log_("TOWN_PORTAL_SURVEY done");
        }

        survey_wait_ = std::numeric_limits<unsigned>::max();
        return;
    }

    memory.store32(hero + creature_portals, 0x001fdfffu); // every teleporter of both lists opened
    send_portal_event(control, scratch_ + 16, uint32_t(rows[survey_step_]));
    survey_wait_ = 300;
}
}
