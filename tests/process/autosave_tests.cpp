// AUTOSAVE_MINUTES: its value, and which save the next autosave may write (runtime/modules/autosave.h).
#include "../../runtime/modules/autosave.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using sacred::Autosave;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Saves {
    fs::path dir = fs::temp_directory_path() / ("autosave_tests." + std::to_string(::getpid()));
    Saves() { fs::create_directories(dir); }
    ~Saves() { fs::remove_all(dir); }
    void write(int slot, const std::string& text, int minutes_ago) {
        const fs::path file = dir / ("GAME" + std::to_string(slot) + ".PAK");
        std::ofstream(file, std::ios::trunc) << text;
        fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::minutes(minutes_ago));
    }
    int next() { return Autosave::next_slot(dir.string()); }
    bool mark(int slot) { return Autosave::mark(dir.string(), slot); }
};
}

int main() {
    check(Autosave::minutes("10") == 10 && Autosave::minutes(" 1\r") == 1 && Autosave::minutes("120") == 120,
          "minutes");
    check(!Autosave::minutes("") && !Autosave::minutes("0") && !Autosave::minutes("121") && !Autosave::minutes("-5") &&
              !Autosave::minutes("5m") && !Autosave::minutes("99999999999"),
          "not minutes");

    Saves saves;
    check(saves.next() == 99, "an empty directory");
    check(!saves.mark(99), "nothing to remember");
    saves.write(99, "a", 30);
    check(saves.mark(99) && saves.next() == 98, "the second slot");
    saves.write(98, "b", 20);
    check(saves.mark(98) && saves.next() == 97, "the third slot");
    saves.write(97, "c", 10);
    check(saves.mark(97) && saves.next() == 99, "the oldest of three");
    saves.write(99, "d", 0);
    check(saves.mark(99) && saves.next() == 98, "the next oldest");

    // The player saves over GAME98: it is the oldest no more and never the autosave's again.
    saves.write(98, "by hand", 60);
    check(saves.next() == 96, "a save by hand is left alone");
    saves.write(96, "e", 0);
    check(saves.mark(96) && saves.next() == 97, "three slots beside it");

    // Same size, another time; and a save without a mark.
    saves.write(97, "x", 90);
    check(saves.next() == 95, "a replaced save of the same size is left alone");
    saves.write(95, "y", 90);
    check(saves.next() == 94, "an unknown save is left alone");
    for (int slot = 50; slot <= 99; ++slot) {
        saves.write(slot, "player", 5);
    }

    check(saves.next() == 0, "no slot left");

    // The installation's folder is Save; only a case-sensitive file system (Linux) tells it from SAVE.
    Saves other;
    other.dir = other.dir / "profile" / "Save";
    fs::create_directories(other.dir);
    const std::string upper = (other.dir.parent_path() / "SAVE").string();
    other.write(99, "a", 5);
    check(Autosave::next_slot(upper) == 98 && Autosave::mark(upper, 99), "the folder in another case");
    std::printf(failures ? "autosave: %d failures\n" : "autosave: OK\n", failures);
    return failures ? 1 : 0;
}
