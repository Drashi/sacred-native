#pragma once
// Opt-in shared stash (Settings.cfg SHARED_STASH : 1, or SACRED_SHARED_STASH=1, which wins; =trace logs what it does).
//
// The personal stash (the chest in town that opens the stash window, inventory entry 0x11) gets a round button above
// its top left corner, drawn like the backpack's sort button: one person while the window shows the hero's own stash,
// two people while it shows the shared one. A click switches between the two. The shared stash is the same size (20 x
// 10 cells) and the same for every hero of the profile: put an item there with one hero, take it out with another.
// Items move in and out of it as in the personal stash (drag and drop, Shift and click); quest items are refused.
// Single player only: in a network game there is no button and the window shows the personal stash as always.
//
// Where the items are. The shared stash's items are real item objects only while it is shown: switching to it creates
// them from the file SAVE/shared_stash.bin, switching back or closing the window writes the file and destroys them.
// While shown they lie in an inventory entry of the runtime's own (index 0x20, one past the 32 entries the game keeps
// and saves), and the object save skips them (tools/lift/generate.py SHARED_STASH_*), so no save game ever holds them.
// The file is written again after every change (an item put in or taken out), atomically (a temporary file renamed
// over it, the previous one kept as shared_stash.bin.bak). An item taken out belongs to the hero from then on and goes
// with the hero's own save; loading an older save of a hero brings back what that hero had then, so an item can
// exist twice that way (accepted: nothing here keeps track of saves).
//
// The button's picture is made at start from the game's own textures (the round button of GUI_MAIN_01 and the
// person icons of GUI_MAIN_ICONS, recoloured like the sort button's arrow) into one more texture, SN_SHARED_STASH.TGA,
// in a copy of PAK/texture03.pak that the profile keeps (shared-stash-texture03.pak) and the game reads in place of
// the installation's: nothing of the game is shipped, and the installation is not changed.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sacred {
class Control;
struct PixelImage;

class SharedStash {
public:
    static constexpr uint32_t columns = 20, rows = 10;
    struct Options {
        bool trace = false;   // a log line for every decision
        std::string save_dir; // <profile>/SAVE: shared_stash.bin
    };

    // One item of the file: its cell (row * columns + column of its top left corner), its type and the bytes its
    // object's save method writes (vtable +0x1c).
    struct Item {
        uint32_t cell = 0, type = 0;
        std::vector<uint8_t> data;
    };

    // The file's bytes, and back (false with *error for anything that is not a version 1 file of 20 x 10 cells).
    static std::vector<uint8_t> encode(const std::vector<Item>& items);
    static bool decode(const std::vector<uint8_t>& bytes, std::vector<Item>& items, std::string* error);
    // Writes `bytes` to `path` through `path`.tmp and a rename, keeping the file it replaces as `path`.bak.
    static bool write_file(const std::string& path, const std::vector<uint8_t>& bytes, std::string* error);

    // The button's texture: 256 x 256 RGBA, transparent but for four 34 x 34 pictures (one person and two people,
    // each in the button's normal and pressed look) made from the backpack's sort button (`button` normal and
    // `pressed`, 34 x 34 RGBA, whose cyan arrow is painted over with the button's grey) and the person icons (`one`,
    // `two`, 15 x 15 RGBA icons with a frame, whose yellow figure is taken).
    static std::vector<uint8_t> button_texture(const std::vector<uint8_t>& button, const std::vector<uint8_t>& pressed,
                                               const std::vector<uint8_t>& one, const std::vector<uint8_t>& two);
    static constexpr const char* texture_name = "SN_SHARED_STASH.TGA";
    // Where each picture lies in the button's texture (left, top; 34 x 34).
    static constexpr uint32_t picture_size = 34, picture_one_x = 0, picture_two_x = 36, picture_pressed_y = 36;
    // A texture pak ("TEX\3") with the entries of `source` (empty: none) and one more, `name` (width x height RGBA,
    // stored as format 6), replacing an entry of that name. False with *error when `source` is not a texture pak.
    static bool pak_with(const std::vector<uint8_t>& source, const std::string& name, uint32_t width, uint32_t height,
                         const std::vector<uint8_t>& rgba, std::vector<uint8_t>& out, std::string* error);
    // Makes `out` (texture03.pak with the button's texture) from the game's texture.pak and the texture03.pak the
    // game would read (may not exist). False with *error.
    static bool build_texture_pak(const std::string& texture_pak, const std::string& texture03, const std::string& out,
                                  std::string* error);

    SharedStash(std::function<void(const std::string&)> log, Options options);
    // At every present of the primary surface, on the guest thread that presents.
    void present(Control& control);

private:
    void tick(Control& control);
    bool make_button(Control& control, uint32_t window);
    void forget(Control& control); // a new stash window: drop the old button and shared state
    void place_button(Control& control, uint32_t window);
    bool make_entry(Control& control, uint32_t personal);
    void show_shared(Control& control, uint32_t window);
    void show_personal(Control& control, uint32_t window);
    std::vector<std::pair<uint32_t, uint32_t>> contents(Control& control) const; // (cell, object number)
    bool save(Control& control);
    void set_view(Control& control, bool shared);
    void note(const std::string& line);

    std::function<void(const std::string&)> log_;
    Options options_;
    bool broken_ = false;
    uint32_t window_ = 0; // the stash window (cUI_Chest) the button was added to
    uint32_t button_ = 0; // cUI_Button2, a child of window_
    uint32_t entry_ = 0;  // the shared stash's cInventoryEntry (guest memory of the runtime)
    uint32_t stream_ = 0; // a memory archive (vtable 0x890c1c) and its buffer
    uint32_t buffer_ = 0;
    uint32_t scratch_ = 0;                             // guest scratch for out arguments
    uint32_t texture_ = 0;                             // texture id of SN_SHARED_STASH.TGA
    bool shared_ = false;                              // the window shows the shared stash
    bool shown_ = false;                               // the window was shown at the last tick
    std::vector<std::pair<uint32_t, uint32_t>> saved_; // the shared stash's contents as last written
    std::string last_note_;
};
}
