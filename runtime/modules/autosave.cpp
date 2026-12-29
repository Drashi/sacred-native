#include "autosave.h"
#include "game_frame.h"
#include "../process/control.h"
#include "../../platform/window_host.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>

namespace sacred {
namespace {
namespace fs = std::filesystem;

// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t engine_cell = 0x00ad6ef8;         // cEngine*
constexpr uint32_t ui_manager_cell = 0x017eebbc;     // cUI_Manager*
constexpr uint32_t network_cell = 0x0182ebec;        // low byte set in a network game
constexpr uint32_t render_thread_flags = 0x00ad6ef4; // bit 0 once the in-game loop runs

constexpr uint32_t local_hero = 0x00603e30;    // thiscall (object manager) -> cCreature*
constexpr uint32_t object_data = 0x005fe000;   // thiscall (object manager, id) -> cObject*
constexpr uint32_t is_enemy = 0x00548f60;      // thiscall (creature, target creature) -> bool
constexpr uint32_t dynamic_cast_ = 0x0084a961; // cdecl (object, 0, source type, target type, 0) -> object or 0
constexpr uint32_t can_save = 0x0075adb0;      // thiscall (ui manager, 1) -> bool: what F9 asks
constexpr uint32_t take_picture = 0x00613670;  // thiscall (engine, 1): the save list's picture, from the screen
constexpr uint32_t object_type_descriptor = 0x008eb648, creature_type_descriptor = 0x008eb660;

// cEngine: the main loop (0x60e549) writes SAVE/GAME<slot>.PAK when it finds the request bit, and clears it.
constexpr uint32_t engine_views = 0x08, engine_view_index = 0x48, engine_flags = 0x54, engine_save_slot = 0x68,
                   engine_save_name = 0x6a, engine_save_kind = 0xac;
constexpr uint32_t save_requests = 0x2c0, save_now = 0x40; // 0x200 loads
constexpr uint32_t save_name_size = engine_save_kind - engine_save_name;
constexpr uint32_t view_pick_begin = 0x96b24, view_pick_end = 0x96b28, pick_entry_size = 0x1c, max_pick_entries = 4096;

constexpr uint32_t ui_flags = 0x08, ui_windows = 0x80, window_console = 9;
constexpr uint32_t ui_in_menus = 0x01, ui_in_game = 0x04, ui_windows_created = 0x08, ui_cinematic = 0x10;
constexpr uint32_t control_flags = 0x10, control_visible = 0x01;
constexpr uint32_t object_id = 0x0c;

constexpr uint64_t second_ns = 1'000'000'000;
constexpr int first_slot = 99, last_slot = 50, slot_count = 3;

const Signature cdecl5{Convention::Cdecl, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}}, ""};
const Signature thiscall1{Convention::Thiscall, ReturnChannel::Eax, {{4}}, ""};
const Signature thiscall2{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}}, ""};

uint32_t call(Control& control, uint32_t target, const Signature& signature, const std::vector<uint64_t>& args) {
    return uint32_t(control.invoke(target, signature, args).integer);
}

uint64_t now_ns() {
    return uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string slot_name(int slot) {
    char text[16];
    std::snprintf(text, sizeof text, "GAME%.2d", slot);
    return text;
}

// What tells the autosave's own file from one the player put in its place.
std::string stamp(const fs::path& file) {
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error) {
        return {};
    }

    const auto time = fs::last_write_time(file, error);
    return error
               ? std::string()
               : "AUTOSAVE 1 " + std::to_string(size) + ' ' + std::to_string(int64_t(time.time_since_epoch().count()));
}
}

// The folder as it is spelled on the disk: the game finds SAVE in any case (the installation calls it Save), a
// case-sensitive file system does not.
static fs::path spelled(const std::string& save_dir) {
    const fs::path wanted = save_dir;
    std::error_code error;
    if (fs::exists(wanted, error)) {
        return wanted;
    }

    const auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : char(c); });
        return text;
    };
    for (fs::directory_iterator entry(wanted.parent_path(), error), end; !error && entry != end;
         entry.increment(error)) {
        if (lower(entry->path().filename().string()) == lower(wanted.filename().string())) {
            return entry->path();
        }
    }

    return wanted;
}

int Autosave::minutes(const std::string& value) {
    int number = 0, digits = 0;
    for (const char c : value) {
        if (c == ' ' || c == '\t' || c == '\r') {
            continue;
        }

        if (c < '0' || c > '9' || ++digits > 3) {
            return 0;
        }

        number = number * 10 + (c - '0');
    }

    return number <= 120 ? number : 0;
}

int Autosave::next_slot(const std::string& save_dir) {
    const fs::path dir = spelled(save_dir);
    int oldest = 0, usable = 0;
    fs::file_time_type oldest_time;
    for (int slot = first_slot; slot >= last_slot && usable < slot_count; --slot) {
        const fs::path file = dir / (slot_name(slot) + ".PAK");
        std::error_code error;
        const fs::file_status status = fs::status(file, error);
        if (status.type() == fs::file_type::not_found) {
            return slot;
        }

        std::ifstream in(dir / (slot_name(slot) + ".autosave"));
        std::string kept;
        if (!std::getline(in, kept) || kept.empty() || kept != stamp(file)) {
            continue; // the player's
        }

        const fs::file_time_type time = fs::last_write_time(file, error);
        if (error) {
            continue;
        }

        ++usable;
        if (!oldest || time < oldest_time) {
            oldest = slot;
            oldest_time = time;
        }
    }

    return oldest;
}

bool Autosave::mark(const std::string& save_dir, int slot) {
    const fs::path dir = spelled(save_dir);
    const std::string text = stamp(dir / (slot_name(slot) + ".PAK"));
    if (text.empty()) {
        return false;
    }

    std::ofstream out(dir / (slot_name(slot) + ".autosave"), std::ios::trunc);
    out << text << '\n';
    out.flush();
    return bool(out);
}

Autosave::Autosave(std::function<void(const std::string&)> log, Options options)
    : log_(std::move(log)), options_(std::move(options)) {
}

void Autosave::note(const std::string& line) {
    if (line != last_note_) {
        last_note_ = line;
        log_("AUTOSAVE " + line);
    }
}

void Autosave::file_opened(const std::string& path, bool write) {
    const std::string slot = save_slot(path);
    if (slot.empty() || !write) {
        return;
    }

    played_ns_ = 0; // any save starts the wait over
    if (slot_ && slot == slot_name(slot_)) {
        written_ = true;
    }
}

void Autosave::present(Control& control) {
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
        log_(std::string("AUTOSAVE_DISABLED ") + error.what());
    }
}

void Autosave::tick(Control& control) {
    Memory& memory = control.memory;
    const uint32_t engine = memory.load32(engine_cell), ui = memory.load32(ui_manager_cell);
    if (!engine || !ui) {
        return;
    }

    if (slot_) {
        if (!(memory.load32(engine + engine_flags) & save_now)) {
            finish(control, engine);
        }

        return;
    }

    // Time counts while frames are drawn: a pause between two (loading, a hidden window) counts as a second at most.
    const uint64_t now = now_ns();
    played_ns_ += last_ns_ ? std::min(now - last_ns_, second_ns) : 0;
    last_ns_ = now;
    if (now - check_ns_ < second_ns) {
        return;
    }

    check_ns_ = now;
    const uint32_t manager = memory.load32(object_manager_cell);
    const uint32_t hero = manager ? call(control, local_hero, thiscall1, {manager}) : 0;
    const uint32_t hero_id = hero ? memory.load32(hero + object_id) : 0;
    if (hero != hero_ || hero_id != hero_id_) {
        hero_ = hero;
        hero_id_ = hero_id;
        played_ns_ = 0;
    }

    if (!hero || played_ns_ < options_.interval_ns) {
        return;
    }

    if (const char* why = refusal(control, ui, engine)) {
        note(std::string("waits: ") + why);
        return;
    }

    request(control, engine);
}

const char* Autosave::refusal(Control& control, uint32_t ui, uint32_t engine) {
    Memory& memory = control.memory;
    if (memory.load32(network_cell) & 0xff) {
        return "network game";
    }

    const uint32_t flags = memory.load32(ui + ui_flags);
    if ((flags & (ui_cinematic | ui_in_menus)) || !(flags & ui_in_game) || !(flags & ui_windows_created)) {
        return "not in the world";
    }

    const uint32_t console = memory.load32(ui + ui_windows + 4 * window_console);
    if ((console && (memory.load32(console + control_flags) & control_visible)) ||
        ui_.read(memory, [](uint32_t) { return 0; }).scope != UiView::Scope::none) {
        return "a window is open";
    }

    if (memory.load32(engine + engine_flags) & save_requests) {
        return "the game is saving or loading";
    }

    if (!(call(control, can_save, thiscall2, {ui, 1}) & 0xff)) {
        return "the game does not allow saving";
    }

    return enemy_on_screen(control, engine, memory.load32(object_manager_cell), hero_) ? "an enemy is near" : nullptr;
}

// The view's pick list holds what the mouse could point at: everything drawn on the screen.
bool Autosave::enemy_on_screen(Control& control, uint32_t engine, uint32_t manager, uint32_t hero) {
    Memory& memory = control.memory;
    const uint32_t index = memory.load32(engine + engine_view_index) & 0xffff;
    const uint32_t view = index < 8 ? memory.load32(engine + engine_views + 4 * index) : 0;
    if (!view) {
        return true;
    }

    const uint32_t begin = memory.load32(view + view_pick_begin), end = memory.load32(view + view_pick_end);
    if (!begin || end < begin || (end - begin) / pick_entry_size > max_pick_entries) {
        return true;
    }

    std::vector<uint32_t> ids; // the calls below may change the list
    for (uint32_t entry = begin; entry + pick_entry_size <= end; entry += pick_entry_size) {
        ids.push_back(memory.load32(entry));
    }

    for (const uint32_t id : ids) {
        if (!id || (id & 0x80000000u) || id == hero_id_) {
            continue;
        }

        const uint32_t object = call(control, object_data, thiscall2, {manager, id});
        const uint32_t creature = object ? call(control, dynamic_cast_, cdecl5,
                                                {object, 0, object_type_descriptor, creature_type_descriptor, 0})
                                         : 0;
        if (creature && (call(control, is_enemy, thiscall2, {hero, creature}) & 0xff)) {
            return true;
        }
    }

    return false;
}

void Autosave::request(Control& control, uint32_t engine) {
    Memory& memory = control.memory;
    const int slot = next_slot(options_.save_dir);
    if (!slot) {
        note("waits: no slot left");
        return;
    }

    // Plain letters: the save list shows question marks for a name in Cyrillic (the story's own saves have them).
    constexpr char title[] = "AUTOSAVE";
    std::vector<uint8_t> name(save_name_size, 0);
    std::copy(std::begin(title), std::end(title), name.begin());

    kept_slot_ = memory.load32(engine + engine_save_slot) & 0xffff;
    kept_name_.assign(save_name_size, 0);
    memory.read(engine + engine_save_name, kept_name_.data(), save_name_size);

    request_ns_ = now_ns();
    call(control, take_picture, thiscall2, {engine, 1});
    const uint16_t number = uint16_t(slot);
    memory.write(engine + engine_save_slot, &number, sizeof number);
    memory.write(engine + engine_save_name, name.data(), save_name_size);
    memory.store32(engine + engine_save_kind, 0); // a save by hand; the story's own saves have a number here
    written_ = false;
    slot_ = slot;
    memory.store32(engine + engine_flags, memory.load32(engine + engine_flags) | save_now);
}

void Autosave::finish(Control& control, uint32_t engine) {
    Memory& memory = control.memory;
    const uint16_t number = uint16_t(kept_slot_);
    memory.write(engine + engine_save_slot, &number, sizeof number);
    memory.write(engine + engine_save_name, kept_name_.data(), save_name_size);
    const int slot = slot_;
    slot_ = 0;
    played_ns_ = 0;
    last_ns_ = 0;
    last_note_.clear();
    if (written_ && mark(options_.save_dir, slot)) {
        log_("AUTOSAVE saved " + slot_name(slot) + " in " + std::to_string((now_ns() - request_ns_) / 1'000'000) +
             " ms");
    } else {
        log_("AUTOSAVE could not save " + slot_name(slot));
    }
}
}
