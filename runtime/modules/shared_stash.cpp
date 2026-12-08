#include "shared_stash.h"
#include "game_frame.h"
#include "../process/control.h"
#include "../ddraw/texture_pak.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

namespace sacred {
namespace {
// Sacred.exe 2.28 (the executable the generated code is pinned to).
constexpr uint32_t object_manager_cell = 0x00ad5c40; // cObjectManager*
constexpr uint32_t type_manager_cell = 0x00aab5e4;   // cTypeManager*
constexpr uint32_t network_cell = 0x0182ebec;        // low byte set in a network game
constexpr uint32_t render_thread_flags = 0x00ad6ef4; // bit 0 once the in-game loop runs

constexpr uint32_t ui_manager_instance = 0x00756f40; // cdecl () -> cUI_Manager*; +0xc0 the stash window
constexpr uint32_t chest_window_vtable = 0x00896330; // cUI_Chest (constructor 0x6acb40); +0x158 its entry
constexpr uint32_t inventories = 0x005debc0;         // cdecl () -> cInventory*
constexpr uint32_t inventory_entry = 0x005dec90;     // thiscall (inventory, u16 index, 0) -> cInventoryEntry*
constexpr uint32_t local_hero = 0x00603e30;          // thiscall (object manager) -> cCreature*
constexpr uint32_t object_create = 0x005fb530;       // thiscall (object manager, type, 0, 0, 0) -> object number
constexpr uint32_t object_data = 0x005fe000;         // thiscall (object manager, number) -> cObject*
constexpr uint32_t object_destroy = 0x005fbdb0;      // thiscall (object manager, number, 1, 0, 0)
constexpr uint32_t dynamic_cast_ = 0x0084a961;       // cdecl (object, 0, from type, to type, 0)
constexpr uint32_t rtti_object = 0x008eb648, rtti_item = 0x0094ebc0;
constexpr uint32_t item_data = 0x005beb30;             // thiscall (item, -1) -> the item's data record
constexpr uint32_t item_family = 0x00426220;           // thiscall (type manager, type) -> family
constexpr uint32_t item_data_bind = 0x005d3ab0;        // cdecl (data record, item, 0) -> what the record keeps at +8
constexpr uint32_t item_size = 0x00428d60;             // thiscall (type manager, type, &width, &height)
constexpr uint32_t entry_put = 0x005d9f00;             // thiscall (entry, cell, number, width, height, 1)
constexpr uint32_t entry_remove = 0x005da630;          // inventory_remove_ref: thiscall (entry, number, 1)
constexpr uint32_t entry_clear = 0x005d9be0;           // thiscall (entry, cell, width, height, 0, 0): the cells only
constexpr uint32_t operator_new = 0x00849842;          // cdecl (size): the heap the window's destructor frees into
constexpr uint32_t button_construct = 0x0072a8f0;      // cUI_Button2: thiscall (button)
constexpr uint32_t control_flags = 0x00732550;         // cUI_Control2_setFlags: thiscall (control, flags)
constexpr uint32_t window_add_child = 0x00727890;      // thiscall (window, control)
constexpr uint32_t control_rectangle = 0x00732350;     // thiscall (control, out {x, y, u16 w, u16 h})
constexpr uint32_t texture_loader = 0x006569c0;        // cdecl () -> cTextureLoader*
constexpr uint32_t texture_id = 0x00657360;            // thiscall (loader, name) -> texture id
constexpr uint32_t memory_archive_vtable = 0x00890c1c; // +4 size, +8 capacity, +0xc position, +0x10 bytes, +0x14
                                                       // flags (bit 0: grows; 0 here: a fixed buffer)
// The item families whose data record keeps a binding to its item that ItemDataMgr::loadHero (0x6058a0, the table at
// 0x607070 for families 5..29) makes again after loading an item.
constexpr bool family_binds(uint32_t family) {
    constexpr uint8_t table[25] = {0, 0, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0};
    return family >= 5 && family < 30 && table[family - 5] == 0;
}
constexpr uint32_t save_version = 27; // the "AMS" version of the game's saves, which loadHero passes to the items

// cInventoryEntry fields.
constexpr uint32_t entry_cells = 0x18, cell_size = 12, entry_size = 0x115c, // u16 width, u16 height
    entry_index = 0x1160, entry_place = 0x1164, entry_bytes = 0x1180;
constexpr uint32_t personal_index = 0x11, shared_index = 0x20;
// cObject fields.
constexpr uint32_t object_number = 0x0c, object_type = 0x10, object_flags = 0x14, object_slot = 0x39;
// cUI_Control2 fields: +0x10 flags (bit 0 shown), +0x24 x, +0x28 y, +0x2c u16 width, +0x2e u16 height (relative to
// the parent +0x50). cUI_Button2: +0x64 the picture's rectangle in its texture (left, right, top, bottom as floats in
// 0..1) and +0x84 its texture, +0x54 and +0x80 for the look while pressed (flag 0x10; cUI_Button2::render 0x72b700).
constexpr uint32_t control_shown = 0x10, control_x = 0x24, control_y = 0x28, control_size = 0x2c, control_parent = 0x50;
// A window's children: a vector of controls, begin +0x78, end +0x7c; its destructor (0x724900) deletes each one.
constexpr uint32_t window_children = 0x78;
constexpr uint32_t button_bytes = 0x100;
constexpr uint32_t buffer_bytes = 0x10000; // one item writes well under a kilobyte

// The guest words of tools/lift/generate.py SHARED_STASH_*.
constexpr uint32_t on_word = 0x01831fd8, view_word = 0x01831fdc, entry_word = 0x01831fe0, button_word = 0x01831fe4,
                   click_word = 0x01831fec;

const Signature cdecl0{Convention::Cdecl, ReturnChannel::Eax, {}, ""};
const Signature cdecl1{Convention::Cdecl, ReturnChannel::Eax, {{4}}, ""};
const Signature cdecl3{Convention::Cdecl, ReturnChannel::Eax, {{4}, {4}, {4}}, ""};
const Signature cdecl5{Convention::Cdecl, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}}, ""};
const Signature thiscall1{Convention::Thiscall, ReturnChannel::Eax, {{4}}, ""};
const Signature thiscall2{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}}, ""};
const Signature thiscall3{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}}, ""};
const Signature thiscall4{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}}, ""};
const Signature thiscall5{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}}, ""};
const Signature thiscall6{Convention::Thiscall, ReturnChannel::Eax, {{4}, {4}, {4}, {4}, {4}, {4}}, ""};

uint32_t call(Control& control, uint32_t target, const Signature& signature, const std::vector<uint64_t>& args) {
    return uint32_t(control.invoke(target, signature, args).integer);
}

uint8_t load8(const Memory& memory, uint32_t address) {
    uint8_t value = 0;
    memory.read(address, &value, 1);
    return value;
}

void store8(Memory& memory, uint32_t address, uint8_t value) {
    memory.write(address, &value, 1);
}

void store16(Memory& memory, uint32_t address, uint16_t value) {
    memory.write(address, &value, 2);
}

bool has_child(const Memory& memory, uint32_t window, uint32_t control) {
    const uint32_t begin = memory.load32(window + window_children), end = memory.load32(window + window_children + 4);
    if (end < begin || end - begin > 0x1000) {
        return false;
    }

    for (uint32_t at = begin; at < end; at += 4) {
        if (memory.load32(at) == control) {
            return true;
        }
    }

    return false;
}

uint32_t entry_of(Control& control, uint32_t index) {
    const uint32_t inventory = call(control, inventories, cdecl0, {});
    return inventory ? call(control, inventory_entry, thiscall3, {inventory, index, 0}) : 0;
}

uint32_t object_of(Control& control, uint32_t number) {
    const uint32_t manager = control.memory.load32(object_manager_cell);
    return manager && number ? call(control, object_data, thiscall2, {manager, number}) : 0;
}

void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(uint8_t(value >> (8 * i)));
    }
}

uint32_t get32(const std::vector<uint8_t>& in, size_t at) {
    return uint32_t(in[at]) | uint32_t(in[at + 1]) << 8 | uint32_t(in[at + 2]) << 16 | uint32_t(in[at + 3]) << 24;
}

constexpr char magic[8] = {'S', 'N', 'S', 'T', 'A', 'S', 'H', '\0'};
constexpr uint32_t file_version = 1;
}

std::vector<uint8_t> SharedStash::encode(const std::vector<Item>& items) {
    std::vector<uint8_t> out(magic, magic + sizeof magic);
    put32(out, file_version);
    put32(out, columns);
    put32(out, rows);
    put32(out, uint32_t(items.size()));
    for (const Item& item : items) {
        put32(out, item.cell);
        put32(out, item.type);
        put32(out, uint32_t(item.data.size()));
        out.insert(out.end(), item.data.begin(), item.data.end());
    }

    return out;
}

bool SharedStash::decode(const std::vector<uint8_t>& bytes, std::vector<Item>& items, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) {
            *error = why;
        }

        return false;
    };
    items.clear();
    if (bytes.size() < sizeof magic + 16 || std::memcmp(bytes.data(), magic, sizeof magic)) {
        return fail("not a shared stash file");
    }

    size_t at = sizeof magic;
    if (get32(bytes, at) != file_version || get32(bytes, at + 4) != columns || get32(bytes, at + 8) != rows) {
        return fail("version " + std::to_string(get32(bytes, at)) + " of " + std::to_string(get32(bytes, at + 4)) +
                    "x" + std::to_string(get32(bytes, at + 8)) + " cells is not known");
    }

    const uint32_t count = get32(bytes, at + 12);
    at += 16;
    if (count > columns * rows) {
        return fail("more items than cells");
    }

    for (uint32_t i = 0; i < count; ++i) {
        if (bytes.size() - at < 12) {
            return fail("cut short");
        }

        Item item;
        item.cell = get32(bytes, at);
        item.type = get32(bytes, at + 4);
        const uint32_t length = get32(bytes, at + 8);
        at += 12;
        if (item.cell >= columns * rows || !item.type || !length || bytes.size() - at < length) {
            return fail("bad item " + std::to_string(i));
        }

        item.data.assign(bytes.begin() + std::ptrdiff_t(at), bytes.begin() + std::ptrdiff_t(at + length));
        at += length;
        items.push_back(std::move(item));
    }

    if (at != bytes.size()) {
        return fail("bytes after the last item");
    }

    return true;
}

bool SharedStash::write_file(const std::string& path, const std::vector<uint8_t>& bytes, std::string* error) {
    const std::string temporary = path + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        out.flush();
        if (!out) {
            if (error) {
                *error = "cannot write " + temporary;
            }

            return false;
        }
    }

    std::error_code code;
    if (std::filesystem::exists(path, code)) {
        std::filesystem::copy_file(path, path + ".bak", std::filesystem::copy_options::overwrite_existing, code);
    }

    std::filesystem::rename(temporary, path, code);
    if (code) {
        if (error) {
            *error = "cannot rename " + temporary + ": " + code.message();
        }

        return false;
    }

    return true;
}

std::vector<uint8_t> SharedStash::button_texture(const std::vector<uint8_t>& button,
                                                 const std::vector<uint8_t>& pressed, const std::vector<uint8_t>& one,
                                                 const std::vector<uint8_t>& two) {
    constexpr uint32_t size = 256, icon = 15;
    std::vector<uint8_t> out(size_t(size) * size * 4, 0);
    // The figure of an icon: its yellow pixels inside the frame (one pixel around).
    auto figure = [](const std::vector<uint8_t>& rgba) {
        std::vector<bool> mask(size_t(icon) * icon, false);
        for (uint32_t y = 1; y + 1 < icon; ++y) {
            for (uint32_t x = 1; x + 1 < icon; ++x) {
                const uint8_t* p = &rgba[(size_t(y) * icon + x) * 4];
                mask[size_t(y) * icon + x] = p[0] > 150 && p[1] > 100 && p[2] < 120 && p[3] > 128;
            }
        }

        return mask;
    };
    auto draw = [&](uint32_t left, uint32_t top, const std::vector<uint8_t>& base, const std::vector<bool>& mask,
                    bool dim) {
        for (uint32_t y = 0; y < picture_size; ++y) {
            std::memcpy(&out[(size_t(top + y) * size + left) * 4], &base[size_t(y) * picture_size * 4],
                        picture_size * 4);
        }

        int32_t x0 = icon, y0 = icon, x1 = -1, y1 = -1;
        for (int32_t y = 0; y < int32_t(icon); ++y) {
            for (int32_t x = 0; x < int32_t(icon); ++x) {
                if (mask[size_t(y) * icon + size_t(x)]) {
                    x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
                }
            }
        }

        if (x1 < 0) {
            return;
        }

        // Centred in the button; a darker edge to the right and below, as the sort button's arrow has.
        const int32_t dx = (int32_t(picture_size) - (x1 - x0 + 1)) / 2 - x0;
        const int32_t dy = (int32_t(picture_size) - (y1 - y0 + 1)) / 2 - y0;
        auto at = [&](int32_t x, int32_t y) {
            return &out[(size_t(int32_t(top) + y + dy) * size + left + x + dx) * 4];
        };
        auto in = [&](int32_t x, int32_t y) {
            return x >= 0 && y >= 0 && x < int32_t(icon) && y < int32_t(icon) && mask[size_t(y) * icon + size_t(x)];
        };
        static const int32_t around[5][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}};
        for (int32_t y = 0; y < int32_t(icon); ++y) {
            for (int32_t x = 0; x < int32_t(icon); ++x) {
                if (!in(x, y)) {
                    continue;
                }

                for (const auto& step : around) {
                    if (!in(x + step[0], y + step[1])) {
                        uint8_t* p = at(x + step[0], y + step[1]);
                        p[0] /= 4, p[1] /= 4, p[2] /= 4;
                    }
                }
            }
        }

        // The arrow's cyan, light at the top and darker below.
        const int top_colour[3] = {136, 221, 238}, bottom_colour[3] = {0, 120, 160};
        for (int32_t y = 0; y < int32_t(icon); ++y) {
            for (int32_t x = 0; x < int32_t(icon); ++x) {
                if (!in(x, y)) {
                    continue;
                }

                uint8_t* p = at(x, y);
                const int t = y1 > y0 ? (y - y0) * 256 / (y1 - y0) : 0;
                for (int k = 0; k < 3; ++k) {
                    const int value = (top_colour[k] * (256 - t) + bottom_colour[k] * t) / 256;
                    p[k] = uint8_t(dim ? value * 55 / 100 : value);
                }

                p[3] = 255;
            }
        }
    };
    // The sort button's arrow (cyan) and its dark edge go; the hole fills in from the grey around it, one ring of
    // pixels at a time.
    auto blank = [](std::vector<uint8_t> rgba) {
        const int32_t n = int32_t(picture_size);
        auto pixel = [&](int32_t x, int32_t y) {
            return &rgba[(size_t(y) * size_t(n) + size_t(x)) * 4];
        };
        std::vector<bool> hole(size_t(n) * size_t(n), false);
        for (int32_t y = 0; y < n; ++y) {
            for (int32_t x = 0; x < n; ++x) {
                const uint8_t* p = pixel(x, y);
                if (p[3] > 128 && p[2] > p[0] + 40) {
                    for (int32_t v = std::max(y - 1, 0); v <= std::min(y + 1, n - 1); ++v) {
                        for (int32_t u = std::max(x - 1, 0); u <= std::min(x + 1, n - 1); ++u) {
                            hole[size_t(v) * size_t(n) + size_t(u)] = pixel(u, v)[3] > 128;
                        }
                    }
                }
            }
        }

        for (bool left = true; left;) {
            left = false;
            std::vector<bool> next = hole;
            for (int32_t y = 0; y < n; ++y) {
                for (int32_t x = 0; x < n; ++x) {
                    if (!hole[size_t(y) * size_t(n) + size_t(x)]) {
                        continue;
                    }

                    int sum[3] = {0, 0, 0}, count = 0;
                    for (int32_t v = std::max(y - 1, 0); v <= std::min(y + 1, n - 1); ++v) {
                        for (int32_t u = std::max(x - 1, 0); u <= std::min(x + 1, n - 1); ++u) {
                            const uint8_t* q = pixel(u, v);
                            if (!hole[size_t(v) * size_t(n) + size_t(u)] && q[3] > 128) {
                                sum[0] += q[0], sum[1] += q[1], sum[2] += q[2], ++count;
                            }
                        }
                    }

                    if (count) {
                        uint8_t* p = pixel(x, y);
                        p[0] = uint8_t(sum[0] / count), p[1] = uint8_t(sum[1] / count), p[2] = uint8_t(sum[2] / count);
                        next[size_t(y) * size_t(n) + size_t(x)] = false;
                    } else {
                        left = true;
                    }
                }
            }

            if (next == hole) {
                break;
            }

            hole = std::move(next);
        }

        return rgba;
    };
    const std::vector<uint8_t> normal_base = blank(button), pressed_base = blank(pressed);
    const std::vector<bool> single = figure(one), pair = figure(two);
    draw(picture_one_x, 0, normal_base, single, false);
    draw(picture_two_x, 0, normal_base, pair, false);
    draw(picture_one_x, picture_pressed_y, pressed_base, single, true);
    draw(picture_two_x, picture_pressed_y, pressed_base, pair, true);
    return out;
}

bool SharedStash::pak_with(const std::vector<uint8_t>& source, const std::string& name, uint32_t width, uint32_t height,
                           const std::vector<uint8_t>& rgba, std::vector<uint8_t>& out, std::string* error) {
    constexpr size_t header = 0x50, index = 0x100;
    auto fail = [&](const std::string& why) {
        if (error) {
            *error = why;
        }

        return false;
    };
    auto same_name = [](const uint8_t* stored, const std::string& wanted) {
        for (size_t i = 0; i < 32; ++i) {
            const char a = char(std::toupper(stored[i])), b = i < wanted.size() ? char(std::toupper(wanted[i])) : 0;
            if (a != b) {
                return false;
            }

            if (!a) {
                return true;
            }
        }

        return true;
    };
    // The entries kept: each its header and bytes, as the source holds them.
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> entries; // kind, header + bytes
    if (!source.empty()) {
        if (source.size() < index || std::memcmp(source.data(), "TEX\3", 4)) {
            return fail("not a texture pak");
        }

        const uint32_t count = get32(source, 4);
        if (index + uint64_t(count) * 12 > source.size()) {
            return fail("truncated index");
        }

        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t kind = get32(source, index + i * 12), offset = get32(source, index + i * 12 + 4),
                           size = get32(source, index + i * 12 + 8);
            if (!size) {
                continue;
            }

            if (uint64_t(offset) + header + size > source.size()) {
                return fail("entry " + std::to_string(i) + " runs past the end");
            }

            if (same_name(source.data() + offset, name)) {
                continue;
            }

            entries.emplace_back(kind, std::vector<uint8_t>(source.begin() + offset,
                                                            source.begin() + offset + std::ptrdiff_t(header + size)));
        }
    }

    // The new entry: format 6, B, G, R, A bytes.
    std::vector<uint8_t> entry(header, 0);
    std::memcpy(entry.data(), name.data(), std::min<size_t>(name.size(), 31));
    entry[32] = uint8_t(width), entry[33] = uint8_t(width >> 8);
    entry[34] = uint8_t(height), entry[35] = uint8_t(height >> 8);
    const uint32_t bytes = width * height * 4, format = 6u | bytes << 8;
    for (int i = 0; i < 4; ++i) {
        entry[36 + size_t(i)] = uint8_t(format >> (8 * i));
    }

    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        entry.push_back(rgba[i + 2]);
        entry.push_back(rgba[i + 1]);
        entry.push_back(rgba[i]);
        entry.push_back(rgba[i + 3]);
    }

    entries.emplace_back(4u, std::move(entry));

    const uint32_t count = uint32_t(entries.size()) + 1; // entry 0 stays empty, as in the game's paks
    out.assign(index, 0);
    std::memcpy(out.data(), "TEX\3", 4);
    std::vector<uint8_t> table(12, 0), blob;
    uint32_t offset = uint32_t(index + 12 * count);
    for (const auto& [kind, data] : entries) {
        put32(table, kind);
        put32(table, offset + uint32_t(blob.size()));
        put32(table, uint32_t(data.size() - header));
        blob.insert(blob.end(), data.begin(), data.end());
    }

    for (int i = 0; i < 4; ++i) {
        out[4 + size_t(i)] = uint8_t(count >> (8 * i));
        out[8 + size_t(i)] = uint8_t(uint32_t(blob.size()) >> (8 * i));
    }

    out.insert(out.end(), table.begin(), table.end());
    out.insert(out.end(), blob.begin(), blob.end());
    return true;
}

bool SharedStash::build_texture_pak(const std::string& texture_pak, const std::string& texture03,
                                    const std::string& out, std::string* error) {
    // The pieces: (texture, left, top, size).
    struct Piece {
        const char* texture;
        uint32_t left, top, size;
        std::vector<uint8_t> rgba;
    };
    // The backpack's sort button (its arrow pointing right), normal and pressed: the same button, only the figure on
    // it differs. The pressed look is never left on (SharedStash::tick).
    Piece pieces[] = {{"GUI_MAIN_02.TGA", 188, 124, picture_size, {}},
                      {"GUI_MAIN_02.TGA", 188, 158, picture_size, {}},
                      {"GUI_MAIN_ICONS.TGA", 1, 1, 15, {}},
                      {"GUI_MAIN_ICONS.TGA", 103, 1, 15, {}}};
    auto wanted = [](const char* name) {
        return !std::strcmp(name, "GUI_MAIN_02.TGA") || !std::strcmp(name, "GUI_MAIN_ICONS.TGA");
    };
    TexturePakStats stats;
    const bool read = texture_pak_read(
        texture_pak,
        [&](unsigned, const char* name, const PixelImage& image, unsigned) {
            for (Piece& piece : pieces) {
                if (!std::strcmp(name, piece.texture) && piece.left + piece.size <= image.width &&
                    piece.top + piece.size <= image.height) {
                    piece.rgba = unpack(image, {int32_t(piece.left), int32_t(piece.top),
                                                int32_t(piece.left + piece.size), int32_t(piece.top + piece.size)});
                }
            }
        },
        stats, error, false, wanted);
    if (!read) {
        return false;
    }

    for (const Piece& piece : pieces) {
        if (piece.rgba.empty()) {
            if (error) {
                *error = std::string(piece.texture) + " not found in " + texture_pak;
            }

            return false;
        }
    }

    const std::vector<uint8_t> rgba = button_texture(pieces[0].rgba, pieces[1].rgba, pieces[2].rgba, pieces[3].rgba);
    std::vector<uint8_t> source;
    if (!texture03.empty() && std::filesystem::is_regular_file(texture03)) {
        std::ifstream in(texture03, std::ios::binary);
        source.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    std::vector<uint8_t> pak;
    if (!pak_with(source, texture_name, 256, 256, rgba, pak, error)) {
        if (error) {
            *error = texture03 + ": " + *error;
        }

        return false;
    }

    // Written only when it changed, so the texture upscale's index of the paks stays valid.
    std::vector<uint8_t> existing;
    if (std::filesystem::is_regular_file(out)) {
        std::ifstream in(out, std::ios::binary);
        existing.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    return existing == pak || write_file(out, pak, error);
}

SharedStash::SharedStash(std::function<void(const std::string&)> log, Options options)
    : log_(std::move(log)), options_(std::move(options)) {
}

void SharedStash::note(const std::string& line) {
    if (options_.trace && line != last_note_) {
        last_note_ = line;
        log_("SHARED_STASH_TRACE " + line);
    }
}

void SharedStash::present(Control& control) {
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
        log_(std::string("SHARED_STASH_DISABLED ") + error.what());
        try {
            control.memory.store32(on_word, 0);
            control.memory.store32(view_word, 0);
            control.memory.store32(button_word + 4, 0);
        } catch (...) {
        }
    }
}

void SharedStash::set_view(Control& control, bool shared) {
    shared_ = shared;
    control.memory.store32(view_word, shared ? shared_index : 0);
}

void SharedStash::tick(Control& control) {
    Memory& memory = control.memory;
    const bool network = (memory.load32(network_cell) & 0xff) != 0;
    const uint32_t ui = call(control, ui_manager_instance, cdecl0, {});
    const uint32_t window = ui ? memory.load32(ui + 0xc0) : 0;
    if (!window || memory.load32(window) != chest_window_vtable) {
        note("no stash window");
        memory.store32(on_word, 0);
        return;
    }

    if (button_ && (window != window_ || !has_child(memory, window, button_))) {
        // A new stash window (the game was quit to the menu and a save loaded): the old one deleted our button with
        // itself, and the hero whose stash was shown is gone. Start over without touching what was freed.
        forget(control);
    }

    const bool shown = (memory.load32(window + control_shown) & 1) != 0;
    if (network) {
        // A network game: the personal stash only, no button.
        if (shared_) {
            show_personal(control, window);
        }

        memory.store32(on_word, 0);
        memory.store32(button_word + 4, 0);
        if (button_) {
            memory.store32(button_ + control_shown, memory.load32(button_ + control_shown) & ~1u);
        }

        shown_ = shown;
        return;
    }

    if (!button_ && !make_button(control, window)) {
        return;
    }

    memory.store32(on_word, 1);
    // Shown, and never left pressed (flag 0x10): cUI_Button2 latches it on a click, which would keep the shared
    // stash's button in its pressed look.
    memory.store32(button_ + control_shown, (memory.load32(button_ + control_shown) | 1u) & ~0x10u);
    const bool click = memory.load32(click_word) != 0;
    memory.store32(click_word, 0);

    if (!shown) {
        // Closed (or never opened): the shared stash's items go back into its file.
        if (shared_) {
            show_personal(control, window);
        }

        memory.store32(button_word + 4, 0);
        shown_ = false;
        return;
    }

    if (!shown_) {
        note("window opened");
    }

    shown_ = true;
    place_button(control, window);
    if (click) {
        if (shared_) {
            show_personal(control, window);
        } else {
            show_shared(control, window);
        }
    }

    if (shared_) {
        // The shared stash's entry draws where the personal one is laid out.
        const uint32_t personal = entry_of(control, personal_index);
        if (personal) {
            memory.store32(entry_ + entry_place, memory.load32(personal + entry_place));
        }

        memory.store32(window + 0x158, entry_);
        if (contents(control) != saved_) {
            save(control);
        }
    }
}

bool SharedStash::make_button(Control& control, uint32_t window) {
    Memory& memory = control.memory;
    if (!scratch_) {
        scratch_ = control.heap.allocate(64);
    }

    // The texture made at start (SharedStash::build_texture_pak); without it no button.
    const uint32_t name = scratch_ + 32;
    const std::string text = texture_name;
    memory.write(name, text.c_str(), text.size() + 1);
    const uint32_t loader = call(control, texture_loader, cdecl0, {});
    texture_ = loader ? call(control, texture_id, thiscall2, {loader, name}) : 0;
    if (!texture_ || texture_ == 0xffffffffu) {
        log_("SHARED_STASH_DISABLED no texture " + text + " (" + std::to_string(texture_) + ")");
        broken_ = true;
        return false;
    }

    // From the game's heap: the window deletes its children when it goes.
    const uint32_t button = call(control, operator_new, cdecl1, {button_bytes});
    if (!button) {
        log_("SHARED_STASH_DISABLED no memory for the button");
        broken_ = true;
        return false;
    }

    std::vector<uint8_t> zero(button_bytes, 0);
    memory.write(button, zero.data(), zero.size());
    call(control, button_construct, thiscall1, {button});
    memory.store32(button + control_parent, window);
    call(control, control_flags, thiscall2, {button, 0x8000005u});
    call(control, window_add_child, thiscall2, {window, button});
    button_ = button;
    window_ = window;
    log_("SHARED_STASH button texture=" + std::to_string(texture_));
    return true;
}

void SharedStash::forget(Control& control) {
    Memory& memory = control.memory;
    // The shared stash's items were written at the last tick; their objects went with the world.
    log_(std::string("SHARED_STASH new window") + (shared_ ? " (shared stash was shown)" : ""));
    button_ = 0;
    window_ = 0;
    shown_ = false;
    set_view(control, false);
    memory.store32(entry_word, 0);
    memory.store32(button_word + 4, 0);
    saved_.clear();
}

void SharedStash::place_button(Control& control, uint32_t window) {
    Memory& memory = control.memory;
    // Above the stash's top left corner, as the backpack's sort button sits below its bottom left one. The stash's
    // cells start 20 pixels below the top of the screen (cUI_Chest's constructor 0x6acb40): the button fills that
    // band and reaches 4 pixels into the stash's frame.
    const uint32_t personal = entry_of(control, personal_index);
    const int32_t grid_x = personal ? int16_t(memory.load32(personal + entry_place) & 0xffff) : 0;
    const int32_t grid_y = personal ? int16_t(memory.load32(personal + entry_place) >> 16) : 20;
    const int32_t size = std::clamp(grid_y + 4, 16, int32_t(picture_size));
    const int32_t window_x = int32_t(memory.load32(window + control_x)),
                  window_y = int32_t(memory.load32(window + control_y));
    memory.store32(button_ + control_x, uint32_t(grid_x - window_x));
    memory.store32(button_ + control_y, uint32_t(grid_y + 4 - size - window_y));
    const uint32_t wh = uint32_t(size) | uint32_t(size) << 16;
    memory.store32(button_ + control_size, wh);

    // The picture: one person for the hero's own stash, two for the shared one, in both looks of the button.
    // In texture coordinates (0..1 of the 256 x 256 texture), left, right, top, bottom: what the game makes of a
    // graphic's pixel rectangle when it loads its UI descriptors.
    // +0x64 is the look the button has, +0x54 the one it takes while pressed (flag 0x10).
    const float left = float(shared_ ? picture_two_x : picture_one_x) / 256.0f,
                pressed_top = float(picture_pressed_y) / 256.0f, span = float(picture_size) / 256.0f;
    const float normal[4] = {left, left + span, 0, span};
    const float pressed[4] = {left, left + span, pressed_top, pressed_top + span};
    memory.write(button_ + 0x64, normal, sizeof normal);
    memory.write(button_ + 0x54, pressed, sizeof pressed);
    memory.store32(button_ + 0x80, texture_);
    memory.store32(button_ + 0x84, texture_);

    call(control, control_rectangle, thiscall2, {button_, scratch_});
    const int32_t x = int32_t(memory.load32(scratch_)), y = int32_t(memory.load32(scratch_ + 4));
    const uint32_t w = memory.load32(scratch_ + 8) & 0xffff, h = memory.load32(scratch_ + 8) >> 16;
    memory.store32(button_word, uint32_t(x & 0xffff) | uint32_t(y & 0xffff) << 16);
    memory.store32(button_word + 4, uint32_t((x + int32_t(w)) & 0xffff) | uint32_t((y + int32_t(h)) & 0xffff) << 16);
    note("button " + std::to_string(x) + "," + std::to_string(y) + " " + std::to_string(w) + "x" + std::to_string(h) +
         " stash " + std::to_string(grid_x) + "," + std::to_string(grid_y) + " window " + std::to_string(window_x) +
         "," + std::to_string(window_y) + " " + std::to_string(memory.load32(window + control_size) & 0xffff) + "x" +
         std::to_string(memory.load32(window + control_size) >> 16));
}

bool SharedStash::make_entry(Control& control, uint32_t personal) {
    Memory& memory = control.memory;
    if (!entry_) {
        entry_ = control.heap.allocate(entry_bytes);
    }

    // A copy of the personal stash's entry (its size, layout and flags) with no item in it.
    std::vector<uint8_t> bytes(entry_bytes);
    memory.read(personal, bytes.data(), bytes.size());
    memory.write(entry_, bytes.data(), bytes.size());
    const uint32_t width = memory.load32(entry_ + entry_size) & 0xffff,
                   height = memory.load32(entry_ + entry_size) >> 16;
    if (width != columns || height != rows) {
        log_("SHARED_STASH_REFUSED the stash is " + std::to_string(width) + "x" + std::to_string(height));
        return false;
    }

    for (uint32_t cell = 0; cell < width * height; ++cell) {
        const uint32_t at = entry_ + entry_cells + cell * cell_size;
        if (memory.load32(at)) {
            const uint32_t w = load8(memory, at + 5), h = load8(memory, at + 6);
            call(control, entry_clear, thiscall6, {entry_, cell, w, h, 0, 0});
        }
    }

    for (uint32_t cell = 0; cell < width * height; ++cell) {
        memory.store32(entry_ + entry_cells + cell * cell_size, 0);
    }

    store16(memory, entry_ + entry_index, uint16_t(shared_index));
    memory.store32(entry_word, entry_);
    return true;
}

std::vector<std::pair<uint32_t, uint32_t>> SharedStash::contents(Control& control) const {
    Memory& memory = control.memory;
    std::vector<std::pair<uint32_t, uint32_t>> items;
    for (uint32_t cell = 0; cell < columns * rows; ++cell) {
        const uint32_t number = memory.load32(entry_ + entry_cells + cell * cell_size);
        if (number) {
            items.emplace_back(cell, number);
        }
    }

    return items;
}

void SharedStash::show_shared(Control& control, uint32_t window) {
    Memory& memory = control.memory;
    const uint32_t personal = entry_of(control, personal_index);
    const uint32_t manager = memory.load32(object_manager_cell);
    const uint32_t hero = manager ? call(control, local_hero, thiscall1, {manager}) : 0;
    if (!personal || !hero || !make_entry(control, personal)) {
        return;
    }

    if (!stream_) {
        stream_ = control.heap.allocate(0x18);
        buffer_ = control.heap.allocate(buffer_bytes);
    }

    // The items of the file, made as ItemDataMgr::loadHero (0x6058a0) makes the hero's: a new object of the type, its
    // load method (vtable +0x1c: archive, 0, the save's version) on the bytes, the object's own number again, the
    // loader's flag fixes, the player slot of the hero, and for some families the data record's binding.
    const std::string path = options_.save_dir + "/shared_stash.bin";
    std::vector<Item> items;
    std::string error;
    if (std::filesystem::exists(path)) {
        std::ifstream in(path, std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!decode(bytes, items, &error)) {
            log_("SHARED_STASH_REFUSED " + path + ": " + error);
            return;
        }
    }

    const uint32_t types = memory.load32(type_manager_cell);
    const uint8_t slot = load8(memory, hero + object_slot);
    unsigned made = 0;
    for (const Item& item : items) {
        if (item.data.size() > buffer_bytes) {
            log_("SHARED_STASH_SKIPPED an item of " + std::to_string(item.data.size()) + " bytes");
            continue;
        }

        const uint32_t number = call(control, object_create, thiscall5, {manager, item.type, 0, 0, 0});
        const uint32_t object = object_of(control, number);
        if (!object) {
            log_("SHARED_STASH_SKIPPED type " + std::to_string(item.type) + ": no object");
            continue;
        }

        memory.write(buffer_, item.data.data(), item.data.size());
        memory.store32(stream_, memory_archive_vtable);
        memory.store32(stream_ + 4, uint32_t(item.data.size()));
        memory.store32(stream_ + 8, uint32_t(item.data.size()));
        memory.store32(stream_ + 0xc, 0);
        memory.store32(stream_ + 0x10, buffer_);
        memory.store32(stream_ + 0x14, 0);
        call(control, memory.load32(memory.load32(object) + 0x1c), thiscall4, {object, stream_, 0, save_version});
        const uint32_t read = memory.load32(stream_ + 0xc);
        memory.store32(object + object_number, number);
        uint32_t flags = memory.load32(object + object_flags) & ~0x200000u;
        const uint32_t cast = call(control, dynamic_cast_, cdecl5, {object, 0, rtti_object, rtti_item, 0});
        if (cast) {
            const uint32_t data = call(control, item_data, thiscall2, {cast, 0xffffffffu});
            if (data && family_binds(call(control, item_family, thiscall2, {types, memory.load32(data)}))) {
                memory.store32(data + 4, memory.load32(data + 4) & 0x7fffffffu);
                memory.store32(data + 8, call(control, item_data_bind, cdecl3, {data, cast, 0}));
            }
        }

        store8(memory, object + object_slot, slot);
        if (flags & 2) {
            flags &= ~0x30u;
        }

        flags &= ~0x10u;
        memory.store32(object + object_flags, flags);
        call(control, item_size, thiscall4, {types, item.type, scratch_, scratch_ + 4});
        const uint32_t w = memory.load32(scratch_), h = memory.load32(scratch_ + 4);
        call(control, entry_put, thiscall6, {entry_, item.cell, number, w, h, 1});
        if (memory.load32(entry_ + entry_cells + item.cell * cell_size) != number) {
            log_("SHARED_STASH_SKIPPED type " + std::to_string(item.type) + ": cell " + std::to_string(item.cell) +
                 " not free");
            call(control, object_destroy, thiscall5, {manager, number, 1, 0, 0});
            continue;
        }

        if (read != item.data.size()) {
            note("type " + std::to_string(item.type) + " read " + std::to_string(read) + " of " +
                 std::to_string(item.data.size()) + " bytes");
        }

        ++made;
    }

    memory.store32(window + 0x158, entry_);
    set_view(control, true);
    saved_ = contents(control);
    log_("SHARED_STASH shown items=" + std::to_string(made));
}

bool SharedStash::save(Control& control) {
    Memory& memory = control.memory;
    std::vector<Item> items;
    const auto now = contents(control);
    for (const auto& [cell, number] : now) {
        const uint32_t object = object_of(control, number);
        if (!object) {
            continue;
        }

        memory.store32(stream_, memory_archive_vtable);
        memory.store32(stream_ + 4, buffer_bytes);
        memory.store32(stream_ + 8, buffer_bytes);
        memory.store32(stream_ + 0xc, 0);
        memory.store32(stream_ + 0x10, buffer_);
        memory.store32(stream_ + 0x14, 0);
        call(control, memory.load32(memory.load32(object) + 0x1c), thiscall4, {object, stream_, 1, 0});
        const uint32_t length = memory.load32(stream_ + 0xc);
        if (!length || length >= buffer_bytes) {
            log_("SHARED_STASH_REFUSED an item wrote " + std::to_string(length) + " bytes; the file stays as it was");
            return false;
        }

        Item item;
        item.cell = cell;
        item.type = memory.load32(object + object_type);
        item.data.resize(length);
        memory.read(buffer_, item.data.data(), length);
        items.push_back(std::move(item));
    }

    std::error_code code;
    std::filesystem::create_directories(options_.save_dir, code);
    std::string error;
    if (!write_file(options_.save_dir + "/shared_stash.bin", encode(items), &error)) {
        log_("SHARED_STASH_REFUSED " + error);
        return false;
    }

    saved_ = now;
    log_("SHARED_STASH saved items=" + std::to_string(items.size()));
    return true;
}

void SharedStash::show_personal(Control& control, uint32_t window) {
    Memory& memory = control.memory;
    // Written once more (unchanged contents write nothing new), then the objects go.
    if (contents(control) != saved_ && !save(control)) {
        // The file could not be written: the items stay where they are, shown, rather than be lost.
        return;
    }

    const uint32_t manager = memory.load32(object_manager_cell);
    for (const auto& [cell, number] : contents(control)) {
        call(control, entry_remove, thiscall3, {entry_, number, 1});
        if (manager) {
            call(control, object_destroy, thiscall5, {manager, number, 1, 0, 0});
        }
    }

    const uint32_t personal = entry_of(control, personal_index);
    memory.store32(window + 0x158, personal);
    set_view(control, false);
    memory.store32(entry_word, 0);
    saved_.clear();
    log_("SHARED_STASH hidden");
}
}
