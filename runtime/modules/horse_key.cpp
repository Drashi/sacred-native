#include "horse_key.h"
#include "game_frame.h"
#include "../process/control.h"
#include "../../platform/window_host.h"
#include <cctype>
#include <cstdlib>
#include <exception>
#include <vector>

namespace sacred {
namespace {
// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t ui_manager_cell = 0x017eebbc;     // cUI_Manager*
constexpr uint32_t render_thread_flags = 0x00ad6ef4; // bit 0 once the in-game loop runs

constexpr uint32_t object_data = 0x005fe000;     // thiscall (object manager, ref) -> cObject*
constexpr uint32_t object_distance = 0x005370b0; // thiscall (object, ref) -> world units, 0x7d00 at most

// cUI_Manager and its controls.
constexpr uint32_t ui_flags = 0x08, ui_windows = 0x80, ui_focus = 0x148;
constexpr uint32_t ui_in_menus = 0x01, ui_in_game = 0x04, ui_windows_created = 0x08, ui_cinematic = 0x10;
constexpr uint32_t control_flags = 0x10, control_visible = 0x01, control_focus = 0x8000;
constexpr uint32_t window_count = 23, window_console = 9;

// The portraits' window, its first portrait (the hero) and the horseshoe below it, shown while the hero owns a horse.
constexpr uint32_t portraits_vtable = 0x008968cc, portraits_hero = 0x154, portraits_horseshoe = 0x1d4;

constexpr uint32_t object_id = 0x0c, creature_horse = 0x570; // the owned horse's ref
constexpr uint32_t receive_order = 0x18;                     // cCreature vtable slot: thiscall (creature, cOrder*)

// The two orders the horseshoe's click gives (portraits' event handler 0x6d6c70).
constexpr uint32_t order_vtable = 0x0089095c, order_size = 0x44;
constexpr uint32_t order_use = 7, order_call_horse = 0x116;
constexpr uint32_t call_distance = 0xfa; // farther than this the click calls the horse

const Signature thiscall2{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}}, ""};

uint32_t call(Control& control, uint32_t target, const std::vector<uint64_t>& args) {
    return uint32_t(control.invoke(target, thiscall2, args).integer);
}

#ifdef SACRED_QA
// SACRED_HORSE_KEY_SPAWN=1 (a throwaway profile): the first press gives a hero without a horse one, beside it.
void spawn_horse(Control& control, uint32_t manager, uint32_t hero) {
    constexpr uint32_t create_by_type = 0x005fba40; // thiscall (object manager, type, position*, ref, 0, 0) -> ref
    constexpr uint32_t set_horse = 0x0055c640;      // thiscall (creature, horse ref, announce to the network)
    constexpr uint32_t type_nature_horse = 0x226, object_position = 0x18;
    const Signature thiscall3{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}}, ""};
    const Signature thiscall6{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}, {4}}, ""};
    const uint32_t horse = uint32_t(
        control.invoke(create_by_type, thiscall6, {manager, type_nature_horse, hero + object_position, 0, 0, 0})
            .integer);
    if (horse) {
        control.invoke(set_horse, thiscall3, {hero, horse, 0});
    }
}
#endif
}

int horse_key(const std::string& name) {
    std::string key;
    for (const char c : name) {
        if (c != ' ' && c != '\t' && c != '\r') {
            key += char(std::toupper(static_cast<unsigned char>(c)));
        }
    }

    if (key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z') {
        return key[0];
    }

    if (key.size() < 2 || key.size() > 3 || key[0] != 'F' ||
        key.find_first_not_of("0123456789", 1) != std::string::npos) {
        return 0;
    }

    const int n = std::atoi(key.c_str() + 1);
    return n >= 1 && n <= 12 ? 111 + n : 0;
}

HorseKey::HorseKey(std::function<void(const std::string&)> log, int key) : log_(std::move(log)), key_(key) {
}

void HorseKey::input(const HostEvent& event) {
    if (event.kind == HostEventKind::KeyDown && event.value == key_ && !event.y) { // y: key repeat
        request_.store(true);
    }
}

void HorseKey::present(Control& control) {
    if (broken_ || !request_.exchange(false)) {
        return;
    }

    try {
        if ((control.memory.load32(render_thread_flags) & 1) && main_loop_present(control)) {
            act(control);
        }
    } catch (const HostStopped&) {
        throw;
    } catch (const std::exception& error) {
        broken_ = true;
        log_(std::string("HORSE_KEY_DISABLED ") + error.what());
    }
}

bool HorseKey::world_takes_keys(Control& control, uint32_t ui) {
    Memory& memory = control.memory;
    const uint32_t flags = memory.load32(ui + ui_flags);
    if ((flags & (ui_cinematic | ui_in_menus)) || !(flags & ui_in_game) || !(flags & ui_windows_created)) {
        return false;
    }

    auto visible = [&](uint32_t object) {
        return object && (memory.load32(object + control_flags) & control_visible);
    };
    if (visible(memory.load32(ui + ui_windows + 4 * window_console))) {
        return false; // the chat line
    }

    // The horseshoe takes clicks beside open windows (the inventory), not under a message box or a dialog.
    const UiView::Scope scope = ui_.read(memory, [](uint32_t) { return 0; }).scope;
    if (scope == UiView::Scope::none) {
        return true;
    }

    const uint32_t focus = memory.load32(ui + ui_focus);
    return scope == UiView::Scope::windows &&
           !(visible(focus) && (memory.load32(focus + control_flags) & control_focus));
}

void HorseKey::act(Control& control) {
    Memory& memory = control.memory;
    const uint32_t ui = memory.load32(ui_manager_cell), manager = memory.load32(object_manager_cell);
    if (!ui || !manager || !world_takes_keys(control, ui)) {
        log_("HORSE_KEY ignored: the world takes no keys");
        return;
    }

    uint32_t portraits = 0;
    for (uint32_t i = 0; i < window_count && !portraits; ++i) {
        const uint32_t window = memory.load32(ui + ui_windows + 4 * i);
        if (window && memory.load32(window) == portraits_vtable) {
            portraits = window;
        }
    }

    if (!portraits || !(memory.load32(portraits + control_flags) & control_visible)) {
        log_("HORSE_KEY ignored: no portrait");
        return;
    }

    const uint32_t hero = call(control, object_data, {manager, memory.load32(portraits + portraits_hero)});
#ifdef SACRED_QA
    if (hero && !memory.load32(hero + creature_horse) && std::getenv("SACRED_HORSE_KEY_SPAWN")) {
        spawn_horse(control, manager, hero);
        log_("HORSE_KEY spawned horse=" + std::to_string(memory.load32(hero + creature_horse)));
        return;
    }
#endif
    const uint32_t horse = hero ? memory.load32(hero + creature_horse) : 0;
    if (!horse || !(memory.load32(portraits + portraits_horseshoe + control_flags) & control_visible) ||
        !call(control, object_data, {manager, horse})) {
        log_("HORSE_KEY ignored: no horse");
        return;
    }

    if (!order_) {
        order_ = control.heap.allocate(order_size);
    }

    for (uint32_t offset = 0; offset < order_size; offset += 4) {
        memory.store32(order_ + offset, 0);
    }

    const uint32_t distance = call(control, object_distance, {hero, horse});
    const bool far_away = distance > call_distance;
    memory.store32(order_, order_vtable);
    memory.store32(order_ + 0x04, far_away ? order_call_horse : order_use);
    if (far_away) {
        memory.store32(order_ + 0x10, horse);
    } else {
        memory.store32(order_ + 0x08, memory.load32(hero + object_id));
        memory.store32(order_ + 0x0c, horse);
        memory.store32(order_ + 0x18, horse);
        memory.store32(order_ + 0x1c, 1);
    }

    call(control, memory.load32(memory.load32(hero) + receive_order), {hero, order_});
    log_(std::string("HORSE_KEY ") + (far_away ? "call" : "ride") + " distance=" + std::to_string(distance));
}
}
