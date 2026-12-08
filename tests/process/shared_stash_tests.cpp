// SHARED_STASH: the file's bytes, its atomic write and the button's texture in a texture pak
// (runtime/modules/shared_stash.h).
#include "../../runtime/modules/shared_stash.h"
#include "../../runtime/ddraw/surface_pixels.h"
#include "../../runtime/ddraw/texture_pak.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

using sacred::SharedStash;
using Item = SharedStash::Item;

Item item(uint32_t cell, uint32_t type, std::vector<uint8_t> data) {
    Item i;
    i.cell = cell;
    i.type = type;
    i.data = std::move(data);
    return i;
}

std::vector<uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void file_round_trip() {
    const std::vector<Item> items = {item(0, 7, {1, 2, 3}), item(199, 12, std::vector<uint8_t>(300, 0xab))};
    const std::vector<uint8_t> bytes = SharedStash::encode(items);
    check(std::memcmp(bytes.data(), "SNSTASH", 8) == 0, "magic");
    std::vector<Item> back;
    std::string error;
    check(SharedStash::decode(bytes, back, &error), "decode");
    check(back.size() == 2 && back[0].cell == 0 && back[0].type == 7 && back[0].data == items[0].data &&
              back[1].cell == 199 && back[1].type == 12 && back[1].data == items[1].data,
          "items come back");
    check(SharedStash::decode(SharedStash::encode({}), back, &error) && back.empty(), "empty stash");

    std::vector<uint8_t> bad = bytes;
    bad[8] = 2; // version
    check(!SharedStash::decode(bad, back, &error) && back.empty(), "unknown version refused");
    bad = bytes;
    bad.pop_back();
    check(!SharedStash::decode(bad, back, &error), "cut short refused");
    bad = bytes;
    bad.push_back(0);
    check(!SharedStash::decode(bad, back, &error), "trailing bytes refused");
    check(!SharedStash::decode(SharedStash::encode({item(200, 1, {1})}), back, &error), "cell past the grid refused");
    check(!SharedStash::decode(SharedStash::encode({item(3, 0, {1})}), back, &error), "type 0 refused");
    check(!SharedStash::decode(SharedStash::encode({item(3, 1, {})}), back, &error), "empty item refused");
    check(!SharedStash::decode({'G', 'A', 'M', 'E'}, back, &error), "other file refused");
}

void atomic_write(const std::filesystem::path& dir) {
    const std::string path = (dir / "shared_stash.bin").string();
    std::string error;
    check(SharedStash::write_file(path, {1, 2}, &error), "first write");
    check(read_file(path) == std::vector<uint8_t>{1, 2}, "first contents");
    check(!std::filesystem::exists(path + ".bak"), "no backup of nothing");
    check(SharedStash::write_file(path, {3}, &error), "second write");
    check(read_file(path) == std::vector<uint8_t>{3}, "second contents");
    check(read_file(path + ".bak") == std::vector<uint8_t>{1, 2}, "previous file kept");
    check(!std::filesystem::exists(path + ".tmp"), "temporary file gone");
}

std::vector<uint8_t> solid(uint32_t size, uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> out;
    for (uint32_t i = 0; i < size * size; ++i) {
        out.insert(out.end(), {r, g, b, 255});
    }

    return out;
}

void button_picture() {
    // A grey button; icons with a dark frame and a yellow figure: a 3 x 5 block (one) and two of them (two).
    std::vector<uint8_t> button = solid(SharedStash::picture_size, 100, 100, 100),
                         pressed = solid(SharedStash::picture_size, 50, 50, 50);
    // A cyan arrow on the button (as on the sort button the pictures are made from), away from the figures.
    for (uint32_t y = 24; y < 27; ++y) {
        for (uint32_t x = 24; x < 28; ++x) {
            uint8_t* p = &button[(y * SharedStash::picture_size + x) * 4];
            p[0] = 0, p[1] = 180, p[2] = 230;
        }
    }

    std::vector<uint8_t> one = solid(15, 20, 20, 20), two = one;
    auto paint = [](std::vector<uint8_t>& icon, uint32_t x0, uint32_t y0) {
        for (uint32_t y = y0; y < y0 + 5; ++y) {
            for (uint32_t x = x0; x < x0 + 3; ++x) {
                uint8_t* p = &icon[(y * 15 + x) * 4];
                p[0] = 240, p[1] = 200, p[2] = 40;
            }
        }
    };
    paint(one, 6, 5);
    paint(two, 3, 5);
    paint(two, 9, 5);
    const std::vector<uint8_t> out = SharedStash::button_texture(button, pressed, one, two);
    check(out.size() == 256 * 256 * 4, "texture size");
    auto pixel = [&](uint32_t x, uint32_t y) {
        return &out[(y * 256 + x) * 4];
    };
    // The figure is centred: one person's block covers the button's centre (16, 16), cyan (blue above red).
    const uint8_t* centre = pixel(SharedStash::picture_one_x + 16, 16);
    check(centre[2] > centre[0] && centre[1] > centre[0] && centre[3] == 255, "one person: cyan figure in the centre");
    check(pixel(SharedStash::picture_one_x + 2, 2)[0] == 100, "one person: button around it");
    // Two people: the gap between the two blocks keeps the button's grey, the blocks are cyan.
    const uint8_t* gap = pixel(SharedStash::picture_two_x + 16, 16);
    check(gap[0] == 100 && gap[2] == 100, "two people: gap between the figures");
    const uint8_t* left = pixel(SharedStash::picture_two_x + 16 - 4, 16);
    check(left[2] > left[0], "two people: left figure");
    // Pressed: the pressed button, the figure dimmed.
    const uint8_t* dim = pixel(SharedStash::picture_one_x + 16, SharedStash::picture_pressed_y + 16);
    check(dim[2] < centre[2] && dim[2] > dim[0], "pressed: dimmed figure");
    check(pixel(SharedStash::picture_one_x + 2, SharedStash::picture_pressed_y + 2)[0] == 50, "pressed: button");
    check(pixel(SharedStash::picture_one_x + 25, 25)[0] == 100 && pixel(SharedStash::picture_one_x + 25, 25)[2] == 100,
          "the button's own arrow painted over");
    check(pixel(SharedStash::picture_two_x + 27, 26)[2] == 100, "painted over on the other picture too");
    check(pixel(200, 200)[3] == 0, "rest transparent");
}

void texture_pak(const std::filesystem::path& dir) {
    std::vector<uint8_t> rgba(4 * 4 * 4);
    for (size_t i = 0; i < rgba.size(); ++i) {
        rgba[i] = uint8_t(i * 7);
    }

    std::vector<uint8_t> first, second;
    std::string error;
    check(SharedStash::pak_with({}, "FIRST.TGA", 4, 4, rgba, first, &error), "pak from nothing");
    std::vector<uint8_t> other = rgba;
    other[0] = 1;
    check(SharedStash::pak_with(first, SharedStash::texture_name, 4, 4, other, second, &error), "pak with one more");
    std::vector<uint8_t> third;
    check(SharedStash::pak_with(second, SharedStash::texture_name, 4, 4, rgba, third, &error), "replaced");
    check(!SharedStash::pak_with({'X', 'Y'}, "A.TGA", 4, 4, rgba, third, &error), "not a pak refused");
    check(SharedStash::pak_with(second, SharedStash::texture_name, 4, 4, rgba, third, &error), "replaced again");

    const auto path = dir / "texture03.pak";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(third.data()), std::streamsize(third.size()));
    }
    std::vector<std::pair<std::string, std::vector<uint8_t>>> seen;
    sacred::TexturePakStats stats;
    check(sacred::texture_pak_read(
              path.string(),
              [&](unsigned, const char* name, const sacred::PixelImage& image, unsigned) {
                  seen.emplace_back(name, sacred::unpack(image));
              },
              stats, &error),
          "the game's reader reads it");
    check(stats.failed == 0 && seen.size() == 2, "two entries");
    check(seen.size() == 2 && seen[0].first == "FIRST.TGA" && seen[0].second == rgba, "kept entry");
    check(seen.size() == 2 && seen[1].first == SharedStash::texture_name && seen[1].second == rgba,
          "button entry replaced, pixels intact");
}
}

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "sacred_shared_stash_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    file_round_trip();
    atomic_write(dir);
    button_picture();
    texture_pak(dir);
    std::filesystem::remove_all(dir);
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }

    std::printf("shared stash: ok\n");
    return 0;
}
