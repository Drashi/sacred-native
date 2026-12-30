// Optional GOG starter exports: initialize once, preserve user slots and keep the installation read only.
#include "runtime/win32/startup.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>

using namespace sacred;
namespace fs = std::filesystem;

namespace {
unsigned checks = 0;
void check(bool value, const char* message) {
    ++checks;
    if (!value) {
        throw GuestFault(message);
    }
}

void write(const fs::path& path, const std::string& value) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << value;
    out.close();
    check(bool(out), "fixture written");
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void start(const fs::path& game, const fs::path& profile) {
    Memory memory;
    Loader loader(memory);
    loader.enable_native_catalog();
    loader.bind();
    Thread thread(memory, 0, {});
    Control control(memory, thread);
    StartupEnvironment environment;
    environment.assets = game.string();
    environment.profile = profile.string();
    environment.command_line = "Sacred.exe";
    Startup files(control, loader, environment);
}

struct Fixture {
    fs::path root, game, profile, source, marker;
    explicit Fixture(const std::string& name)
        : root(fs::absolute("build/tests/profile/" + name)), game(root / "game"), profile(root / "profile"),
          source(game / "__support/save/save"), marker(profile / ".gog-heroes-initialized") {
        fs::remove_all(root);
        write(game / "Settings.cfg", "LANGUAGE : US\n");
    }
    ~Fixture() { fs::remove_all(root); }
    void start() const { ::start(game, profile); }
    void presets() const {
        write(source / "hero06.pax", "preset-six");
        write(source / "hero07.pax", "preset-seven");
    }
    bool staged() const {
        if (fs::exists(profile)) {
            for (const auto& entry : fs::recursive_directory_iterator(profile)) {
                if (entry.path().filename().string().find(".starter-hero-") == 0) {
                    return true;
                }
            }
        }
        return false;
    }
};

void initialization() {
    Fixture fixture("new");
    fixture.presets();
    write(fixture.source / "GAME01.PAK", "not an exported hero");
    write(fixture.source / "hero6.pax", "not a slot filename");
    write(fixture.source / "hero0x.pax", "not a slot filename");
    fixture.start();
    check(read(fixture.profile / "Save/hero06.pax") == "preset-six", "first preset seeded");
    check(read(fixture.profile / "Save/hero07.pax") == "preset-seven", "second preset seeded");
    check(fs::is_regular_file(fixture.marker), "initialization recorded");
    check(!fs::exists(fixture.profile / "Save/GAME01.PAK"), "installer saves are not imported");
    check(!fs::exists(fixture.profile / "Save/hero6.pax") && !fs::exists(fixture.profile / "Save/hero0x.pax"),
          "only exported slot filenames are imported");
    check(read(fixture.source / "hero06.pax") == "preset-six", "source unchanged");
    check(!fs::equivalent(fixture.source / "hero06.pax", fixture.profile / "Save/hero06.pax"),
          "profile owns a separate copy of the preset");
    check(!fixture.staged(), "staging cleaned after success");

    write(fixture.profile / "Save/hero06.pax", "user export");
    fs::remove(fixture.profile / "Save/hero07.pax");
    fixture.start();
    check(read(fixture.profile / "Save/hero06.pax") == "user export", "later exports preserved");
    check(!fs::exists(fixture.profile / "Save/hero07.pax"), "deliberate deletion is not undone");
    check(read(fixture.source / "hero06.pax") == "preset-six", "editing a profile does not edit the source");
}

void existing_profile() {
    Fixture fixture("existing");
    fixture.presets();
    write(fixture.profile / "sAvE/HeRo06.PaX", "existing export");
    write(fixture.profile / "sAvE/GAME01.PAK", "saved campaign");
    write(fixture.profile / "Settings.cfg", "LANGUAGE : IT\n");
    fixture.start();
    check(read(fixture.profile / "sAvE/HeRo06.PaX") == "existing export", "occupied slot preserved ignoring case");
    check(read(fixture.profile / "sAvE/hero07.pax") == "preset-seven", "missing slot added to existing Save folder");
    check(read(fixture.profile / "sAvE/GAME01.PAK") == "saved campaign", "saved campaign preserved");
    check(read(fixture.profile / "Settings.cfg") == "LANGUAGE : IT\n", "existing settings preserved");
    check(fs::exists(fixture.marker), "existing profile migrated");
}

void installation_export() {
    Fixture fixture("installation");
    fixture.presets();
    write(fixture.game / "SAVE/HERO06.PAX", "installation export");
    fixture.start();
    check(!fs::exists(fixture.profile / "Save/hero06.pax"), "installation export is not shadowed by a preset");
    check(read(fixture.game / "SAVE/HERO06.PAX") == "installation export", "installation export unchanged");
    check(read(fixture.profile / "Save/hero07.pax") == "preset-seven", "unoccupied slot imported independently");
}

void optional_data() {
    Fixture fixture("optional");
    fixture.start();
    check(!fs::exists(fixture.marker) && !fs::exists(fixture.profile / "Save"), "absent installer data is a no-op");
    fs::create_directories(fixture.source);
    fixture.start();
    check(!fs::exists(fixture.marker), "empty installer directory does not complete initialization");
    fixture.presets();
    fixture.start();
    check(read(fixture.profile / "Save/hero06.pax") == "preset-six", "later installed presets can be seeded");
}

void mixed_case() {
    Fixture fixture("case");
    write(fixture.game / "__SuPpOrT/SaVe/sAvE/HeRo06.PAX", "mixed case preset");
    fixture.start();
    check(read(fixture.profile / "Save/hero06.pax") == "mixed case preset", "installer paths are case insensitive");
}

void deferred_initialization() {
    Fixture fixture("retry");
    fixture.presets();
    write(fixture.source / "hero07.pax", "");
    fixture.start();
    check(!fs::exists(fixture.marker), "incomplete initialization can be retried");
    check(!fs::exists(fixture.profile / "Save/hero07.pax"), "empty preset is not published");
    check(!fixture.staged(), "staging cleaned after failure");
    write(fixture.profile / "Save/hero06.pax", "user export after partial initialization");
    write(fixture.source / "hero07.pax", "repaired preset");
    fixture.start();
    check(read(fixture.profile / "Save/hero06.pax") == "user export after partial initialization",
          "retry preserves occupied slots");
    check(read(fixture.profile / "Save/hero07.pax") == "repaired preset" && fs::exists(fixture.marker),
          "repaired installer data completes initialization");
}

void escaped_paths() {
    for (bool source_escape : {false, true}) {
        Fixture fixture(source_escape ? "source-symlink" : "destination-symlink");
        write(fixture.root / "outside/hero06.pax", "outside data");
        if (source_escape) {
            fs::create_directories(fixture.source);
            fs::create_symlink(fixture.root / "outside/hero06.pax", fixture.source / "hero06.pax");
        } else {
            fixture.presets();
            fs::create_directories(fixture.profile);
            fs::create_directory_symlink(fixture.root / "outside", fixture.profile / "Save");
        }
        fixture.start();
        check(read(fixture.root / "outside/hero06.pax") == "outside data", "outside files unchanged");
        check(!fs::exists(fixture.root / "outside/hero07.pax"), "no file copied outside the profile");
        check(!fs::exists(fixture.marker), "escaped paths do not complete initialization");
    }
}

void concurrent_initialization() {
    Fixture fixture("concurrent");
    fixture.presets();
    write(fixture.profile / "Settings.cfg", "LANGUAGE : US\n");
    std::exception_ptr errors[2];
    auto run = [&](unsigned index) {
        try {
            fixture.start();
        } catch (...) {
            errors[index] = std::current_exception();
        }
    };
    std::thread first(run, 0), second(run, 1);
    first.join();
    second.join();
    check(!errors[0] && !errors[1], "concurrent initialization does not fail startup");
    check(read(fixture.profile / "Save/hero06.pax") == "preset-six" &&
              read(fixture.profile / "Save/hero07.pax") == "preset-seven",
          "concurrent initialization publishes complete presets");
    check(fs::exists(fixture.marker) && !fixture.staged(), "concurrent initialization completes without staging leaks");
}

void guest_exports(const fs::path& game) {
    Fixture fixture("guest-exports");
    write(fixture.profile / "Settings.cfg", "LANGUAGE : US\n");
    Memory memory;
    Loader loader(memory);
    const char* names[] = {"Sacred.exe", "granny.dll", "tincat2.dll"};
    for (size_t i = 0; i < sacred_modules.size(); ++i) {
        loader.map_file((game / names[i]).string(), sacred_modules[i]);
    }

    loader.enable_native_catalog();
    loader.bind();
    Thread thread(memory, 0, {});
    Control control(memory, thread);
    StartupEnvironment environment;
    environment.assets = game.string();
    environment.profile = fixture.profile.string();
    Startup files(control, loader, environment);
    const auto source = files.install_path("__support/save/save");
    if (!fs::is_regular_file(source / "hero06.pax") || !fs::is_regular_file(source / "hero07.pax")) {
        std::printf("SKIP guest exports: no GOG starter heroes in this installation\n");
        return;
    }

    files.bind();
    auto call = [&](const char* name, const std::vector<uint64_t>& args) {
        return control
            .invoke(loader.resolve("kernel32.dll", name),
                    {Convention::Stdcall, ReturnChannel::Eax, std::vector<Argument>(args.size()), ""}, args)
            .integer;
    };
    const uint32_t scratch = control.heap.allocate(1024);
    const char query[] = "Save\\hero*.pax";
    memory.write(scratch, query, sizeof query);
    const uint32_t found = uint32_t(call("FindFirstFileA", {scratch, scratch + 128}));
    check(found != UINT32_MAX, "guest sees exported heroes through FindFirstFileA");
    std::set<std::string> exported;
    do {
        char name[260]{};
        memory.read(scratch + 128 + 44, name, sizeof name);
        check(std::memchr(name, 0, sizeof name) != nullptr, "guest filename is terminated");
        check(exported.insert(name).second, "guest enumeration does not repeat filenames");
        check(exported.size() <= 100, "guest enumeration terminates");
    } while (call("FindNextFileA", {found, scratch + 128}));
    check(call("FindClose", {found}) == 1, "guest search handle closes");

    for (const char* name : {"hero06.pax", "hero07.pax"}) {
        check(exported.count(name) != 0, "GOG starter slot is enumerated by the guest");
        const auto expected = read(source / name);
        check(!expected.empty() && expected.size() < UINT32_MAX, "real exported hero fits a guest read");
        const auto path = std::string("SAVE/") + name;
        memory.write(scratch, path.c_str(), path.size() + 1);
        const uint32_t handle =
            uint32_t(files.call(StartupApi::CreateFileA, {scratch, 0x80000000, 1, 0, 3, 0, 0}).integer);
        check(handle != UINT32_MAX, "guest opens the exported hero");
        const uint32_t size = uint32_t(expected.size()), buffer = control.heap.allocate(size);
        check(files.call(StartupApi::ReadFile, {handle, buffer, size, scratch + 512, 0}).integer == 1,
              "guest reads the exported hero");
        check(memory.load32(scratch + 512) == size, "guest read returns the complete size");
        std::string actual(size, '\0');
        memory.read(buffer, actual.data(), size);
        check(actual == expected, "guest reads byte-identical GOG preset data");
        check(files.call(StartupApi::CloseHandle, {handle}).integer == 1, "guest file handle closes");
    }
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 2) {
            guest_exports(fs::canonical(argv[1]));
            std::printf("PASS profile guest exports: %u checks\n", checks);
            return 0;
        }

        initialization();
        existing_profile();
        installation_export();
        optional_data();
        mixed_case();
        deferred_initialization();
        escaped_paths();
        concurrent_initialization();
        std::printf("PASS profile starter heroes: %u checks\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL profile starter heroes: %s\n", error.what());
        return 1;
    }
}
