#include "runtime/win32/localization.h"
#include "runtime/win32/menu.h"
#include "runtime/win32/startup.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

using namespace sacred;
static unsigned checks;
#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        ++checks;                                                                                                      \
        if (!(x))                                                                                                      \
            throw GuestFault(std::string("CHECK ") + #x);                                                              \
    } while (0)

static void put(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        bytes.at(offset + i) = uint8_t(value >> (i * 8));
    }
}

static std::vector<uint8_t> table() {
    // Two unterminated UTF-16LE strings, including an accented character and a surrogate pair.
    std::vector<uint8_t> bytes(44);
    put(bytes, 0, 2);
    put(bytes, 4, 10);
    put(bytes, 8, 32);
    put(bytes, 16, 2);
    put(bytes, 20, 20);
    put(bytes, 24, 34);
    put(bytes, 28, 1);
    put(bytes, 32, 6);
    bytes[36] = 'A';
    bytes[38] = 0xe8;
    bytes[40] = 0x3d;
    bytes[41] = 0xd8;
    bytes[42] = 0x00;
    bytes[43] = 0xde;
    return bytes;
}

static std::vector<uint8_t> sound_table() {
    constexpr uint32_t data = 0x100 + 50000 * 12;
    std::vector<uint8_t> bytes(data + 8);
    bytes[0] = 'S';
    bytes[1] = 'N';
    bytes[2] = 'D';
    bytes[3] = 1;
    put(bytes, 4, 50000);
    put(bytes, 0x100 + 2 * 12, 32);
    put(bytes, 0x100 + 2 * 12 + 4, data);
    put(bytes, 0x100 + 2 * 12 + 8, 4);
    put(bytes, 0x100 + 16600 * 12, 33);
    put(bytes, 0x100 + 16600 * 12 + 4, data + 4);
    put(bytes, 0x100 + 16600 * 12 + 8, 4);
    bytes[data] = 'A';
    bytes[data + 4] = 'B';
    return bytes;
}

static bool sound_valid(const std::vector<uint8_t>& bytes) {
    std::istringstream file(std::string(bytes.begin(), bytes.end()), std::ios::binary);
    std::string error;
    const bool valid = validate_sound_archive(file, error);
    CHECK(valid == error.empty());
    return valid;
}

static void sound_tests() {
    CHECK(localized_sound_path(" IT ") == "PAK/sound.it.pak");
    CHECK(localized_sound_path("uS") == "PAK/sound.us.pak");
    CHECK(localized_sound_path("ZZ") == "PAK/sound.zz.pak");
    CHECK(localized_sound_path("../it").empty());
    CHECK(localized_sound_path("it/us").empty());
    CHECK(localized_sound_path("").empty());
    const auto valid = sound_table();
    CHECK(sound_valid(valid));
    auto bad_field = [&](size_t at, uint32_t value) {
        auto bytes = valid;
        put(bytes, at, value);
        CHECK(!sound_valid(bytes));
    };
    bad_field(0, 0);
    bad_field(0, 0x02444e53);
    bad_field(4, UINT32_MAX);
    bad_field(4, 49999);
    bad_field(0x100 + 2 * 12, 1);
    bad_field(0x100 + 2 * 12 + 4, 0x100);
    bad_field(0x100 + 2 * 12 + 4, UINT32_MAX - 2);
    bad_field(0x100 + 2 * 12 + 8, UINT32_MAX);
    bad_field(0x100 + 2 * 12 + 8, 0);
    bad_field(0x100 + 2 * 12 + 8, 9);
    bad_field(0x100 + 2 * 12 + 8, 64 * 1024 * 1024 + 1);
    for (size_t size : {size_t(0), size_t(7), size_t(255), valid.size() - 9, valid.size() - 1}) {
        CHECK(!sound_valid(std::vector<uint8_t>(valid.begin(), valid.begin() + size)));
    }

    auto fewer = valid;
    for (unsigned i = 0; i < 12; ++i) {
        fewer[0x100 + 16600 * 12 + i] = 0;
    }

    CHECK(sound_valid(fewer)); // Localizations can leave some implicit sample slots empty.
    for (unsigned i = 0; i < 12; ++i) {
        fewer[0x100 + 2 * 12 + i] = 0;
    }

    CHECK(!sound_valid(fewer));
}

static void format_tests() {
    CHECK(normalize_language(" IT\r\n") == "it");
    CHECK(normalize_language("uS") == "us");
    CHECK(normalize_language("ZZ") == "zz");
    CHECK(normalize_language("pt-BR") == "pt-br");
    CHECK(localization_path(" SP ") == "scripts/sp/global.res");
    CHECK(localization_path(" embedded ").empty());
    for (const std::string language : {"", " ", "i", "../it", "it/..", "it\\us", "/it", "it:us", "it.us", "it us",
                                       "123", "abcdefghijklmnop", "\xc3\xa8"}) {
        CHECK(normalize_language(language).empty());
        CHECK(localization_path(language).empty());
    }

    CHECK(normalize_language(std::string("it\0us", 5)).empty());
    std::string error;
    const auto valid = table();
    CHECK(validate_text_resource(valid, error));
    CHECK(error.empty());
    auto encoded = valid;
    CHECK(encode_text_resource(encoded));
    CHECK(encoded != valid);
    auto decoded = encoded;
    CHECK(decode_text_resource(decoded));
    CHECK(decoded == valid);
    std::vector<uint8_t> vector{0, 0, 1, 0, 0xff, 0xff, 0x34, 0x12};
    const std::vector<uint8_t> expected{0xad, 0x45, 0xac, 0x45, 0x53, 0xba, 0x67, 0xa8};
    CHECK(encode_text_resource(vector));
    CHECK(vector == expected);
    CHECK(decode_text_resource(vector));
    CHECK(vector == (std::vector<uint8_t>{0, 0, 1, 0, 0xff, 0xff, 0x34, 0x12}));
    vector.push_back(1);
    const auto odd = vector;
    CHECK(!encode_text_resource(vector) && vector == odd);
    CHECK(!decode_text_resource(vector) && vector == odd);

    for (size_t size = 0; size < valid.size(); ++size) {
        CHECK(!validate_text_resource(std::vector<uint8_t>(valid.begin(), valid.begin() + size), error));
    }

    auto bad_field = [&](size_t offset, uint32_t value) {
        auto bytes = valid;
        put(bytes, offset, value);
        CHECK(!validate_text_resource(bytes, error));
        CHECK(!error.empty());
    };
    bad_field(0, 0);
    bad_field(0, UINT32_MAX);
    bad_field(0, 0x10000000); // Would wrap a 32-bit count * 16 calculation.
    bad_field(8, 0);
    bad_field(8, 33);
    bad_field(8, UINT32_MAX - 1);
    bad_field(16, 3);
    bad_field(16, UINT32_MAX - 1);
    bad_field(16, 0x80000000);
    bad_field(20, 10);
    bad_field(20, 9);
    bad_field(20, 0x80000000);
    bad_field(28, 2);
    bad_field(40, 0x0041d800);
    bad_field(40, 0x0041dc00);
    auto large = valid;
    large.resize(localization_size_limit + 2);
    CHECK(!validate_text_resource(large, error));

    auto external = valid;
    external.push_back(0); // Trailing bytes are preserved, not compared with the English file size.
    external.push_back(0);
    external[36] = 'B';
    auto prepared = prepare_text_resource(external, encoded, error);
    CHECK(!prepared.empty() && prepared.size() == external.size());
    CHECK(decode_text_resource(prepared) && prepared == external);
    auto rearranged = valid;
    put(rearranged, 8, 34);
    put(rearranged, 16, 6);
    put(rearranged, 24, 32);
    put(rearranged, 32, 2);
    CHECK(!prepare_text_resource(rearranged, encoded, error).empty());
    rearranged = valid;
    rearranged[36] = 0;
    CHECK(validate_text_resource(rearranged, error));
    put(rearranged, 16, 0);
    CHECK(!prepare_text_resource(rearranged, encoded, error).empty());
    external[4] = 11;
    CHECK(prepare_text_resource(external, encoded, error).empty());
    external = valid;
    external[28] = 3;
    CHECK(prepare_text_resource(external, encoded, error).empty());
    external = valid;
    put(external, 0, 1);
    CHECK(validate_text_resource(external, error));
    CHECK(prepare_text_resource(external, encoded, error).empty());
    external = valid;
    for (unsigned i = 0; i < 16; ++i) {
        std::swap(external[4 + i], external[20 + i]);
    }

    CHECK(prepare_text_resource(external, encoded, error).empty());
    CHECK(prepare_text_resource(valid, valid, error).empty());
}

static void write(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    CHECK(bool(std::ofstream(path, std::ios::binary)
                   .write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()))));
}

static void file_tests() {
    const auto root = std::filesystem::absolute("build/tests/localization/files");
    std::filesystem::remove_all(root);
    const auto path = root / "global.res";
    std::vector<uint8_t> bytes{9};
    std::string error;
    CHECK(!read_text_resource_file(path, bytes, error) && bytes.empty() && !error.empty());
    for (const auto& malformed :
         {std::vector<uint8_t>{}, std::vector<uint8_t>{1, 2}, std::vector<uint8_t>{1, 2, 3, 4, 5}}) {
        write(path, malformed);
        CHECK(!read_text_resource_file(path, bytes, error) && bytes.empty() && !error.empty());
    }

    write(path, table());
    CHECK(read_text_resource_file(path, bytes, error) && bytes == table() && error.empty());
    CHECK(validate_text_translation(bytes, table(), error));
    CHECK(!read_embedded_text_resource(root / "missing.exe", bytes, error) && bytes.empty() && !error.empty());
    CHECK(!read_embedded_text_resource(path, bytes, error) && bytes.empty() && !error.empty());
    std::filesystem::remove_all(root);
}

static void resource_tests(const std::string& assets, const std::string& scenario) {
    Memory memory;
    Loader loader(memory);
    const char* names[] = {"Sacred.exe", "granny.dll", "tincat2.dll"};
    for (size_t i = 0; i < sacred_modules.size(); ++i) {
        loader.map_file(assets + "/" + names[i], sacred_modules[i]);
    }

    loader.enable_native_catalog();
    loader.bind();
    Thread thread(memory, 0, {});
    Control control(memory, thread);
    const auto profile = std::filesystem::absolute("build/tests/localization/" + scenario);
    std::filesystem::remove_all(profile);
    write(profile / "Settings.cfg", {});
    StartupEnvironment environment;
    environment.assets = assets;
    environment.profile = profile.string();
    Startup files(control, loader, environment);
    const auto original_sound = files.read_path("PAK/sound.pak");
    const auto sound = profile / "PaK/SoUnD.Zz.PaK";
    auto sound_bytes = sound_table();
    if (scenario == "valid") {
        write(sound, sound_bytes);
    } else if (scenario == "malformed") {
        write(sound, {1, 2, 3, 4});
    } else if (scenario == "incompatible") {
        put(sound_bytes, 4, 49999);
        write(sound, sound_bytes);
    } else if (scenario == "symlink") {
        std::filesystem::create_directories(sound.parent_path());
        std::filesystem::create_symlink(std::filesystem::canonical(assets) / "Sacred.exe", sound);
    }

    std::vector<std::string> sound_log;
    CHECK(select_localized_sound(files, {scenario == "unset" ? "" : "ZZ", [&](const std::string& line) {
                                             sound_log.push_back(line);
                                         }}) == (scenario == "valid"));
    CHECK(!sound_log.empty());
    CHECK(files.read_path(".\\PAK\\SOUND.PAK") == (scenario == "valid" ? sound : original_sound));
    CHECK(files.read_path("PAK/texture.pak") == files.install_path("PAK/texture.pak"));
    if (scenario == "valid") {
        CHECK(files.install_path("PAK/sound.pak") == original_sound);
        CHECK(files.write_path("PAK/sound.pak") != sound);
        // Exercise the same CreateFileA/ReadFile boundary reached through the guest CRT's fopen.
        const uint32_t buffer = control.heap.allocate(uint32_t(sound_bytes.size()) + 64);
        memory.write(buffer, ".\\PAK\\SOUND.PAK", 16);
        const uint32_t handle =
            uint32_t(files.call(StartupApi::CreateFileA, {buffer, 0x80000000, 1, 0, 3, 0, 0}).integer);
        CHECK(handle != UINT32_MAX);
        CHECK(files.call(StartupApi::ReadFile, {handle, buffer + 32, sound_bytes.size(), buffer + 16, 0}).integer == 1);
        CHECK(memory.load32(buffer + 32) == 0x01444e53 && memory.load32(buffer + 36) == 50000);
        CHECK(memory.load32(buffer + 16) == sound_bytes.size());
        CHECK(memory.load32(buffer + 32 + 0x100 + 50000 * 12) == 'A');
        CHECK(memory.load32(buffer + 36 + 0x100 + 50000 * 12) == 'B');
        CHECK(files.call(StartupApi::CloseHandle, {handle}).integer == 1);
        control.heap.free(buffer);
        // The resolver keeps a single selected file for all subsequent opens.
        CHECK(files.read_path("pak/sound.pak") == sound);
    } else {
        CHECK(sound_log.back().find("using installed sound.pak") != std::string::npos);
    }
    const uint32_t scratch = control.heap.allocate(32);
    memory.write(scratch, "BiNaRy", 7);
    uint32_t localized_address = 0;
    {
        Menu menu(control, loader, profile.string(), nullptr, &files);
        std::vector<std::string> log;
        menu.localization({scenario == "unset"      ? ""
                           : scenario == "embedded" ? "EMBEDDED"
                                                    : "ZZ",
                           [&](const std::string& line) {
                               log.push_back(line);
                           }});
        menu.bind();
        auto call = [&](const char* name, const std::vector<uint64_t>& args) {
            return uint32_t(
                control
                    .invoke(loader.resolve("kernel32.dll", name),
                            {Convention::Stdcall, ReturnChannel::Eax, std::vector<Argument>(args.size()), ""}, args)
                    .integer);
        };
        // Locate BINARY/107 independently in the PE: preserve its directory and original bytes.
        const auto& module = loader.modules().front();
        const uint32_t root = module.base + module.directories[2].first;
        uint32_t handle = 0;
        auto word = [&](uint32_t p) -> uint32_t {
            uint8_t bytes[2];
            memory.read(p, bytes, 2);
            return uint16_t(bytes[0]) | uint16_t(bytes[1]) << 8;
        };
        for (unsigned i = 0; i < word(root + 12); ++i) {
            const uint32_t entry = root + 16 + i * 8;
            const uint32_t name = root + (memory.load32(entry) & 0x7fffffff);
            std::string type;
            for (unsigned j = 0; j < word(name); ++j) {
                type += char(word(name + 2 + j * 2));
            }

            if (type != "BINARY") {
                continue;
            }

            const uint32_t node = root + (memory.load32(entry + 4) & 0x7fffffff);
            for (unsigned j = 0; j < word(node + 12) + word(node + 14); ++j) {
                const uint32_t child = node + 16 + j * 8;
                if (memory.load32(child) == 107) {
                    const uint32_t languages = root + (memory.load32(child + 4) & 0x7fffffff);
                    handle = root + memory.load32(languages + 20);
                }
            }
        }

        CHECK(handle != 0);
        const uint32_t original_address = module.base + memory.load32(handle),
                       original_size = memory.load32(handle + 4);
        std::vector<uint8_t> original(original_size);
        memory.read(original_address, original.data(), original.size());
        auto external = original;
        CHECK(decode_text_resource(external));
        std::string error;
        CHECK(validate_text_resource(external, error));
        if (scenario == "valid") {
            std::vector<uint8_t> reference;
            CHECK(read_embedded_text_resource(std::filesystem::path(assets) / "Sacred.exe", reference, error));
            CHECK(reference == external); // Independent runtime and launcher PE traversal agree byte-for-byte.
        }
        // Synthetic translation: change one character and grow the resource without storing a game fixture.
        uint32_t text_offset = 4;
        for (unsigned i = 0; i < 4; ++i) {
            text_offset += uint32_t(external[8 + i]) << (8 * i);
        }

        external.at(text_offset) = 'X';
        external.push_back(0);
        external.push_back(0);
        const auto path = profile / "ScRiPtS/Zz/GlObAl.ReS";
        if (scenario == "valid") {
            write(path, external);
            CHECK(files.read_path("scripts/zz/global.res") == path);
        } else if (scenario == "malformed") {
            write(path, {1, 2, 3, 4});
        } else if (scenario == "incompatible") {
            put(external, 4, 48);
            write(path, external);
        } else if (scenario == "symlink") {
            std::filesystem::create_directories(path.parent_path());
            std::filesystem::create_symlink(std::filesystem::canonical(assets) / "Sacred.exe", path);
        }

        CHECK(call("FindResourceA", {0, 107, scratch}) == handle);
        const uint32_t data = call("LoadResource", {0, handle});
        const uint32_t size = call("SizeofResource", {0, handle});
        if (scenario == "valid") {
            CHECK(data != original_address && size == external.size());
            localized_address = data;
            std::vector<uint8_t> bytes(size);
            memory.read(data, bytes.data(), bytes.size());
            CHECK(decode_text_resource(bytes) && bytes == external);
            std::filesystem::remove(path); // Repeated lookups retain the selected bytes, without reopening the file.
        } else {
            CHECK(data == original_address && size == original_size);
            CHECK(!log.empty() && log.back().find("using embedded text") != std::string::npos);
            std::filesystem::remove(path);
            write(path, external); // A cached fallback is stable too.
        }

        const auto messages = log.size();
        CHECK(call("LockResource", {data}) == data);
        CHECK(call("FreeResource", {data}) == 0);
        CHECK(call("FindResourceA", {layout::exe, 107, scratch}) == handle);
        CHECK(call("LoadResource", {layout::exe, handle}) == data);
        CHECK(call("SizeofResource", {layout::exe, handle}) == size);
        CHECK(log.size() == messages);
        CHECK(call("LockResource", {data}) == data);
        std::vector<uint8_t> unchanged(original.size());
        memory.read(original_address, unchanged.data(), unchanged.size());
        CHECK(unchanged == original && memory.load32(handle + 4) == original_size);
        const auto version = call("FindResourceA", {0, 1, 16});
        CHECK(version && version != handle);
        CHECK(call("SizeofResource", {0, version}) == 0x390);
        const auto version_data = call("LoadResource", {0, version});
        CHECK(version_data == layout::exe + memory.load32(version));
        CHECK(call("LockResource", {version_data}) == version_data);
        CHECK(call("FindResourceA", {0, 0xffff, 16}) == 0);
    }

    if (localized_address) {
        CHECK(!memory.readable(localized_address, 1));
    }

    std::filesystem::remove_all(profile);
}

int main(int argc, char** argv) {
    try {
        format_tests();
        sound_tests();
        file_tests();
        if (argc == 2) {
            for (const std::string scenario :
                 {"unset", "embedded", "missing", "malformed", "incompatible", "symlink", "valid"}) {
                resource_tests(argv[1], scenario);
            }
        }

        std::printf("LOCALIZATION_OK checks=%u\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "LOCALIZATION_FAIL %s\n", error.what());
        return 1;
    }
}
