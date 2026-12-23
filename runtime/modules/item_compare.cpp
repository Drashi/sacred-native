#include "item_compare.h"
#include "../process/control.h"
#include "../../platform/window_host.h"
#include <algorithm>
#include <cmath>
#include <exception>

namespace sacred {
namespace {
// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t item_types_cell = 0x00aab5e4;     // the item type table
constexpr uint32_t local_hero = 0x00603e30;          // thiscall (object manager) -> cCreature*
constexpr uint32_t object_data = 0x005fe000;         // thiscall (object manager, id) -> cObject*
constexpr uint32_t dynamic_cast_ = 0x0084a961;       // cdecl (object, 0, source type, target type, 0) -> object or 0
constexpr uint32_t object_type_descriptor = 0x008eb648, item_type_descriptor = 0x0094ebc0;
constexpr uint32_t worn_in_slot = 0x00556f50;    // thiscall (creature, slot) -> id; 0 for an empty or natural one
constexpr uint32_t slot_takes_type = 0x0043efc0; // thiscall (type table, slot, type) -> bool
constexpr uint32_t can_wear = 0x0054abe0;        // thiscall (creature, id, 1: whatever its attributes) -> bool
constexpr uint32_t guest_allocate = 0x008321a0;  // cdecl (bytes): the small block allocator of the string class
constexpr uint32_t string_append = 0x004d2ba0;   // thiscall (string, first, last, a byte of scratch)
constexpr uint32_t text_by_id = 0x00672c90;      // thiscall (text manager, id) -> string*; manager + 0xc for none
constexpr uint32_t object_id = 0x0c, object_type = 0x10;
constexpr uint32_t last_slot = 0x11;

// Each item class's vtable and its tooltip method (slot +0x44): thiscall (item, string*, item data or 0, 0, flags).
constexpr uint32_t tooltip_slot = 0x44;
constexpr struct {
    uint32_t vtable, method;
} classes[] = {
    {0x00891b0c, 0x005c5360}, // cItemBase
    {0x00891ab4, 0x005c5360}, // cArrow3D
    {0x00891a64, 0x005ba5f0}, // cArmor3D
    {0x00891b60, 0x005c95c0}, // cBsItem3D
    {0x00891c50, 0x005cbc20}, // cRing3D
    {0x00891cf0, 0x005cc3c0}, // cShield3D
    {0x00891d40, 0x005cc780}, // cSpecial3D
    {0x00891de0, 0x005ced90}, // cWeapon3D
};
constexpr uint32_t full_tooltip = 0x5f; // the flags of the tooltip under the mouse
constexpr uint32_t tokens = layout::hle_end - 0x11000;
constexpr uint32_t max_text = 0x1000;
// The labels the tooltip methods use: numbers of texts, and the hash of a name with bit 31 set.
constexpr uint32_t price = 1055, level = 1070, minimum_level = 0x80000000u | 0x15f7a8cf, drains_own_life = 1127;

const Signature cdecl1{Convention::Cdecl, ReturnChannel::Eax, {{4}}, ""};
const Signature cdecl5{Convention::Cdecl, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}}, ""};
const Signature thiscall1{Convention::Thiscall, ReturnChannel::Eax, {{4}}, ""};
const Signature thiscall2{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}}, ""};
const Signature thiscall3{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}}, ""};
const Signature thiscall4{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}}, ""};
const Signature thiscall5{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}}, ""};

uint32_t call(Control& control, uint32_t target, const Signature& signature, const std::vector<uint64_t>& args) {
    return uint32_t(control.invoke(target, signature, args).integer);
}

// The game's string: first character, end, end of the block.
std::u16string read_string(Memory& memory, uint32_t string) {
    const uint32_t begin = memory.load32(string), end = memory.load32(string + 4);
    if (!begin || end < begin || (end - begin) / 2 > max_text) {
        return {};
    }

    std::u16string text((end - begin) / 2, u'\0');
    if (!text.empty()) {
        memory.read(begin, text.data(), text.size() * 2);
    }

    return text;
}

std::string utf8(const std::u16string& text) {
    std::string out;
    for (const char16_t c : text) {
        if (c < 0x80) {
            out += c == u'\n' ? '|' : char(c);
        } else if (c < 0x800) {
            out += char(0xc0 | (c >> 6));
            out += char(0x80 | (c & 0x3f));
        } else {
            out += char(0xe0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3f));
            out += char(0x80 | (c & 0x3f));
        }
    }

    return out;
}
}

namespace {
bool digit(char16_t c) {
    return c >= u'0' && c <= u'9';
}

std::u16string trim(const std::u16string& text) {
    const size_t first = text.find_first_not_of(u' '), last = text.find_last_not_of(u' ');
    return first == std::u16string::npos ? std::u16string() : text.substr(first, last - first + 1);
}

// The lines without colours (\cAARRGGBB, \wAARRGGBB). An icon (\g, 8 characters of colour, 8 of its number) stays, in
// one colour, where a number follows it (the protection by damage type); elsewhere it is decoration.
std::vector<std::u16string> plain_lines(const std::u16string& text) {
    std::vector<std::u16string> lines(1);
    for (size_t i = 0; i < text.size(); ++i) {
        const char16_t c = text[i], kind = i + 1 < text.size() ? text[i + 1] : u'\0';
        if (c == u'\n') {
            lines.emplace_back();
        } else if (c == u'\\' && (kind == u'c' || kind == u'w') && i + 10 <= text.size()) {
            i += 9;
        } else if (c == u'\\' && kind == u'g' && i + 18 <= text.size()) {
            size_t next = i + 18; // past the number's own colour
            while (next + 10 <= text.size() && text[next] == u'\\' &&
                   (text[next + 1] == u'c' || text[next + 1] == u'w')) {
                next += 10;
            }

            if (next < text.size() && digit(text[next])) {
                lines.back() += u"\\gffffffff" + text.substr(i + 10, 8);
            }

            i += 17;
        } else if (c == u'\\' && (kind == u'c' || kind == u'w' || kind == u'g')) {
            break; // cut short
        } else {
            lines.back() += c;
        }
    }

    return lines;
}

// A number at `i`, moving `i` past it: digits with an optional fraction.
double number(const std::u16string& text, size_t& i) {
    double value = 0, unit = 1;
    for (; i < text.size() && digit(text[i]); ++i) {
        value = value * 10 + (text[i] - u'0');
    }

    if (i + 1 < text.size() && (text[i] == u'.' || text[i] == u',') && digit(text[i + 1])) {
        for (++i; i < text.size() && digit(text[i]); ++i) {
            unit /= 10;
            value += (text[i] - u'0') * unit;
        }
    }

    return value;
}

struct Value {
    std::u16string before, after;
    double value = 0;
    bool percent = false;
};

// "Damage: 51-64", "+42%  dexterity", "Movement: - 10.00%": the first number of the line.
bool parse(const std::u16string& line, Value& out) {
    size_t begin = 0;
    while (begin < line.size() && !digit(line[begin])) {
        ++begin;
    }

    if (begin == line.size()) {
        return false;
    }

    size_t end = begin;
    out.value = number(line, end);
    if (end + 1 < line.size() && line[end] == u'-' && digit(line[end + 1])) {
        ++end;
        out.value = (out.value + number(line, end)) / 2;
    }

    // The sign belongs to the number, not to the label; a hyphen within a word does not.
    size_t sign = begin;
    while (sign > 0 && (line[sign - 1] == u'+' || line[sign - 1] == u'-' || line[sign - 1] == u' ')) {
        --sign;
        if (line[sign] == u'-') {
            out.value = -out.value;
        }
    }

    out.percent = end < line.size() && line[end] == u'%';
    out.before = trim(line.substr(0, sign));
    out.after = trim(line.substr(end + (out.percent ? 1 : 0)));
    // What follows in brackets is the game's note on the same number.
    if (!out.after.empty() && (out.after[0] == u'(' || out.after[0] == u'[')) {
        out.after.clear();
    }

    return true;
}

bool labelled(const Value& value, const std::vector<std::u16string>& labels) {
    return std::any_of(labels.begin(), labels.end(),
                       [&](const std::u16string& label) { return !label.empty() && value.before == label + u":"; });
}

// The numbers of a tooltip, below its first line, the name (which may hold numbers of its own: "(0/2)").
std::vector<Value> values(const std::u16string& text, const std::vector<std::u16string>& ignored) {
    std::vector<Value> all;
    const auto add = [&](const Value& value) {
        const auto same = std::find_if(all.begin(), all.end(), [&](const Value& v) {
            return v.before == value.before && v.after == value.after && v.percent == value.percent;
        });
        if (same == all.end()) {
            all.push_back(value);
        } else {
            same->value += value.value;
        }
    };

    const std::vector<std::u16string> lines = plain_lines(text);
    for (size_t n = 1; n < lines.size(); ++n) {
        const std::u16string& line = lines[n];
        Value value;
        size_t icon = line.find(u"\\g");
        if (icon == std::u16string::npos) {
            if (parse(line, value) && !labelled(value, ignored)) {
                add(value);
            }

            continue;
        }

        // "Protection: <icon>3<icon>1 [4]": a number for each icon.
        const std::u16string label = trim(line.substr(0, icon));
        while (icon != std::u16string::npos) {
            size_t at = icon + 18;
            value.before = label + u" " + line.substr(icon, 18);
            value.value = number(line, at);
            add(value);
            icon = line.find(u"\\g", at);
        }
    }

    return all;
}

std::u16string signed_number(double value) {
    const int64_t tenths = std::llround(std::fabs(value) * 10);
    std::string digits = std::to_string(tenths / 10);
    if (tenths % 10) {
        digits += "." + std::to_string(tenths % 10);
    }

    return (value < 0 ? u"-" : u"+") + std::u16string(digits.begin(), digits.end());
}
}

std::vector<ItemCompare::Change> ItemCompare::changes(const std::u16string& worn, const std::u16string& item,
                                                      const Labels& labels) {
    std::vector<Value> old = values(worn, labels.ignored);
    std::vector<Change> out;
    const auto add = [&](const Value& value, double from, double to) {
        if (std::fabs(to - from) >= 0.05) {
            out.push_back({value.before, value.after, from, to, value.percent, labelled(value, labels.harmful)});
        }
    };

    for (const Value& value : values(item, labels.ignored)) {
        const auto same = std::find_if(old.begin(), old.end(), [&](const Value& v) {
            return v.before == value.before && v.after == value.after && v.percent == value.percent;
        });
        add(value, same == old.end() ? 0 : same->value, value.value);
        if (same != old.end()) {
            old.erase(same);
        }
    }

    for (const Value& value : old) {
        add(value, value.value, 0);
    }

    return out;
}

std::u16string ItemCompare::text(const std::u16string& worn, const std::vector<Change>& changes,
                                 const std::string& language) {
    if (changes.empty()) {
        return {};
    }

    const std::string code = language.substr(0, 2);
    const std::u16string title = code == "RU" || code == "ru"   ? u"Вместо: "
                                 : code == "DE" || code == "de" ? u"Statt: "
                                                                : u"Instead of: ";
    std::u16string out = u"\\cffffffff" + title + trim(plain_lines(worn)[0]) + u"\n";
    for (const Change& change : changes) {
        out += change.better() ? u"\\cff30ff30" : u"\\cffff5050";
        out += change.before;
        if (!change.before.empty() && change.before.find(u"\\g") == std::u16string::npos) {
            out += u" ";
        }

        out += signed_number(change.to - change.from);
        if (change.percent) {
            out += u"%";
        }

        if (!change.after.empty()) {
            out += u" " + change.after;
        }

        out += u"\n";
    }

    return out;
}

ItemCompare::ItemCompare(std::function<void(const std::string&)> log, bool trace, std::string language)
    : log_(std::move(log)), trace_(trace), language_(std::move(language)) {
}

void ItemCompare::bind(Control& control) {
    Memory& memory = control.memory;
    uint32_t token = tokens;
    for (const auto& item : classes) {
        const uint32_t slot = item.vtable + tooltip_slot;
        if (memory.load32(slot) != item.method) {
            throw GuestFault("ITEM_COMPARE: not the item class table of Sacred.exe 2.28");
        }
    }

    for (const auto& item : classes) {
        const uint32_t slot = item.vtable + tooltip_slot, page = slot & ~0xfffu;
        control.host(
            token, thiscall5,
            [this, method = item.method](Control& c, const std::vector<uint64_t>& args) {
                return Result{tooltip(c, method, args), {}};
            },
            "ItemCompare::tooltip");
        memory.protect(page, 0x1000, Read | Write, "sacred.exe");
        memory.store32(slot, token);
        memory.protect(page, 0x1000, Read, "sacred.exe");
        token += layout::token_stride;
    }
}

uint32_t ItemCompare::tooltip(Control& control, uint32_t method, const std::vector<uint64_t>& args) {
    const uint32_t result = call(control, method, thiscall5, args);
    if (!broken_ && (uint32_t(args[4]) & full_tooltip) == full_tooltip) {
        try {
            add(control, method, args);
        } catch (const HostStopped&) {
            throw;
        } catch (const std::exception& error) {
            broken_ = true;
            log_(std::string("ITEM_COMPARE_DISABLED ") + error.what());
        }
    }

    return result;
}

std::u16string ItemCompare::label(Control& control, uint32_t id) {
    // Without such a text the game returns the empty string at +0xc of the manager: here a zeroed block.
    const uint32_t none = control.heap.allocate(0x20);
    const std::vector<uint8_t> zero(0x20);
    control.memory.write(none, zero.data(), zero.size());
    const std::u16string text = read_string(control.memory, call(control, text_by_id, thiscall2, {none, id}));
    control.heap.free(none);
    return trim(text.substr(0, text.find(u'\0')));
}

std::u16string ItemCompare::worn_text(Control& control, uint32_t item, uint32_t flags) {
    Memory& memory = control.memory;
    const uint32_t method = memory.load32(memory.load32(item) + tooltip_slot);
    const auto* known = std::find_if(std::begin(classes), std::end(classes),
                                     [&](const auto& c) { return c.vtable == memory.load32(item); });
    if (!scratch_) {
        scratch_ = control.heap.allocate(16);
        const uint32_t block = call(control, guest_allocate, cdecl1, {0x10});
        memory.store32(scratch_, block);
        memory.store32(scratch_ + 8, block + 0x10);
    }

    const uint32_t begin = memory.load32(scratch_);
    const uint16_t zero = 0;
    memory.write(begin, &zero, sizeof zero);
    memory.store32(scratch_ + 4, begin);
    call(control, known == std::end(classes) ? method : known->method, thiscall5, {item, scratch_, 0, 0, flags});
    return read_string(memory, scratch_);
}

void ItemCompare::add(Control& control, uint32_t method, const std::vector<uint64_t>& args) {
    Memory& memory = control.memory;
    (void)method;
    const uint32_t item = uint32_t(args[0]), string = uint32_t(args[1]), flags = uint32_t(args[4]);
    const uint32_t manager = memory.load32(object_manager_cell), types = memory.load32(item_types_cell);
    const uint32_t hero = manager ? call(control, local_hero, thiscall1, {manager}) : 0;
    const uint32_t id = memory.load32(item + object_id), type = memory.load32(item + object_type);
    if (!hero || !types || !(call(control, can_wear, thiscall3, {hero, id, 1}) & 0xff)) {
        return;
    }

    std::vector<uint32_t> worn;
    for (uint32_t slot = 0; slot <= last_slot; ++slot) {
        const uint32_t other = call(control, worn_in_slot, thiscall2, {hero, slot});
        if (!other) {
            continue;
        }

        if (other == id) {
            return; // the hovered item is worn
        }

        if (!(call(control, slot_takes_type, thiscall3, {types, slot, type}) & 0xff)) {
            continue;
        }

        const uint32_t object = call(control, object_data, thiscall2, {manager, other});
        const uint32_t data =
            object ? call(control, dynamic_cast_, cdecl5, {object, 0, object_type_descriptor, item_type_descriptor, 0})
                   : 0;
        if (data && std::find(worn.begin(), worn.end(), data) == worn.end()) {
            worn.push_back(data);
        }
    }

    const std::u16string mine = read_string(memory, string);
    if (trace_) {
        log_("ITEM_COMPARE item type=" + std::to_string(type) + " worn=" + std::to_string(worn.size()) + " " +
             utf8(mine));
    }

    if (worn.empty()) {
        return;
    }

    if (labels_.ignored.empty()) {
        labels_.ignored = {label(control, price), label(control, level), label(control, minimum_level)};
        labels_.harmful = {label(control, drains_own_life)};
    }

    std::u16string best;
    int best_score = 0;
    bool chosen = false;
    for (const uint32_t other : worn) {
        const std::u16string theirs = worn_text(control, other, flags);
        if (trace_) {
            log_("ITEM_COMPARE worn type=" + std::to_string(memory.load32(other + object_type)) + " " + utf8(theirs));
        }

        const std::vector<Change> all = changes(theirs, mine, labels_);
        int score = 0;
        for (const Change& change : all) {
            score += change.better() ? 1 : -1;
        }

        if (!chosen || score > best_score) {
            chosen = true;
            best = text(theirs, all, language_);
            best_score = score;
        }
    }

    if (best.empty()) {
        return;
    }

    if (!mine.empty() && mine.back() != u'\n') {
        best.insert(best.begin(), u'\n');
    }

    if (trace_) {
        log_("ITEM_COMPARE shown " + utf8(best));
    }

    const uint32_t bytes = uint32_t(best.size() * 2), copy = control.heap.allocate(bytes + 2);
    memory.write(copy, best.data(), bytes);
    call(control, string_append, thiscall4, {string, copy, copy + bytes, scratch_ + 12});
    control.heap.free(copy);
}
}
