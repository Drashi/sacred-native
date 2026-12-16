// The launcher's settings page model: Settings.cfg editing that keeps the game's lines, the option choices and the
// screen size (runtime/launcher/settings.h).
#include "runtime/launcher/settings.h"
#include <cstdio>
#include <string>
#include <fstream>

using namespace sacred::launcher;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}

bool offers(const std::vector<Choice>& choices, const std::string& value) {
    for (const auto& choice : choices) {
        if (choice.value == value) {
            return true;
        }
    }

    return false;
}

void put(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        bytes.at(offset + i) = uint8_t(value >> (8 * i));
    }
}

std::vector<uint8_t> text_table() {
    std::vector<uint8_t> bytes(22);
    put(bytes, 0, 1);
    put(bytes, 4, 10);
    put(bytes, 8, 16);
    put(bytes, 16, 2);
    bytes[20] = 'A';
    return bytes;
}

std::vector<uint8_t> sound_table() {
    constexpr uint32_t data = 0x100 + 50000 * 12;
    std::vector<uint8_t> bytes(data + 4);
    put(bytes, 0, 0x01444e53); // SND version 1
    put(bytes, 4, 50000);
    put(bytes, 0x100 + 2 * 12, 32);
    put(bytes, 0x100 + 2 * 12 + 4, data);
    put(bytes, 0x100 + 2 * 12 + 8, 4);
    bytes[data] = 'A';
    return bytes;
}

void installed_languages() {
    namespace fs = std::filesystem;
    const fs::path root = "build/tests/launcher/languages", game = root / "game", profile = root / "profile";
    const auto scripts = game / "ScRiPtS", profile_scripts = profile / "sCrIpTs";
    fs::remove_all(root);
    fs::create_directories(game);
    fs::create_directories(profile);
    const auto reference = text_table(), sound = sound_table();
    auto write = [&](const fs::path& path, const std::vector<uint8_t>& bytes) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        check(bool(out), "language fixture written");
    };
    auto file = [&](const fs::path& path, bool empty = false) {
        const auto ext = path.extension();
        write(path, empty ? std::vector<uint8_t>{} : ext == ".pak" || ext == ".PAK" ? sound : reference);
    };
    auto discover = [&] {
        return installed_language_choices(game, profile, &reference);
    };
    auto found = discover();
    check(found.text.size() == 1 && found.text[0].value == "EMBEDDED", "embedded text fallback is always listed");
    check(found.voices.size() == 1 && found.voices[0].value.empty(), "installed audio fallback is always available");
    check(found.embedded_valid && !found.installed_audio_valid && found.voice_errors.count("") == 1,
          "missing installed audio is diagnosed independently of embedded text");
    file(game / "PAK/sound.pak");
    file(scripts / "It/GLOBAL.RES");
    file(game / "PAK/SOUND.US.PAK");
    file(game / "PAK/sound.fr.pak", true);
    file(game / "PAK/sound.it.bad.pak");
    file(scripts / "i/global.res");
    fs::create_directories(scripts / "de");
    fs::create_directories(game / "PAK/sound.de.pak");
    file(profile_scripts / "pT-Br/Global.Res");
    file(profile / "pAk/Sound.PT-BR.pak");
    file(profile_scripts / "it/global.res");
    file(scripts / "fr/global.res");
    fs::create_directories(profile_scripts / "FR/GLOBAL.RES"); // Masks the installation's valid FR path.
    file(scripts / "embedded/global.res");
    file(root / "outside.res");
    fs::create_directories(scripts / "ru");
    fs::create_symlink(fs::absolute(root / "outside.res"), scripts / "ru/global.res");
    fs::create_symlink(fs::absolute(root / "outside.res"), game / "PAK/sound.ru.pak");
    found = discover();
    check(found.text.size() == 3 && offers(found.text, "IT") && offers(found.text, "PT-BR"),
          "text choices contain only existing installation/profile resources, deduplicated");
    check(found.voices.size() == 3 && offers(found.voices, "US") && offers(found.voices, "PT-BR"),
          "audio choices contain only existing localized archives");
    check(!offers(found.text, "DE") && !offers(found.text, "FR"), "missing or masked text files are not offered");
    check(!offers(found.voices, "IT") && !offers(found.voices, "FR") && !offers(found.voices, "DE"),
          "text availability does not imply audio availability; empty files and directories are omitted");
    check(!offers(found.text, "RU") && !offers(found.voices, "RU"), "escaping symlinks are not offered");
    check(!offers(found.text, "I") && !offers(found.voices, "IT.BAD"), "unsafe or invalid codes are not offered");
    check(found.text[1].label == "Italian" && found.voices[1].label == "English", "known codes use readable labels");
    check(found.text[2].label == "PT-BR", "other installed codes remain supported");
    check(found.embedded_valid && found.installed_audio_valid, "both default resources have been validated");
    check(found.text_errors.count("FR") == 1 && found.voice_errors.count("FR") == 1,
          "unreadable and empty packs have rejection reasons");
    check(found.text_errors.count("RU") == 1 && found.voice_errors.count("RU") == 1,
          "blocked paths are diagnosed without opening them");
    fs::remove(profile_scripts / "FR/GLOBAL.RES");
    check(offers(discover().text, "FR"), "missing overlay falls back to installed file");
    auto different_size = reference;
    different_size.resize(28);
    put(different_size, 16, 8);
    write(profile_scripts / "it/global.res", different_size);
    check(offers(discover().text, "IT"), "valid translation with different lengths and total size is offered");
    auto incompatible = reference;
    put(incompatible, 4, 11);
    write(profile_scripts / "it/global.res", incompatible);
    found = discover();
    check(!offers(found.text, "IT") && found.text_errors.at("IT").find("IDs or flags") != std::string::npos,
          "incompatible profile IDs mask valid installed text and explain the rejection");
    put(incompatible, 4, 10);
    put(incompatible, 12, 1);
    write(profile_scripts / "it/global.res", incompatible);
    check(!offers(discover().text, "IT"), "incompatible text flags are excluded");
    write(profile_scripts / "it/global.res", {1, 0, 0, 0});
    check(!offers(discover().text, "IT"), "truncated text directory is excluded");
    auto invalid_range = reference;
    put(invalid_range, 8, UINT32_MAX - 1);
    write(profile_scripts / "it/global.res", invalid_range);
    check(!offers(discover().text, "IT"), "overflowing text offsets are excluded");
    file(profile_scripts / "it/global.res");
    auto invalid_sound = sound;
    put(invalid_sound, 0x100 + 2 * 12 + 8, UINT32_MAX);
    write(profile / "pAk/sound.us.pak", invalid_sound);
    found = discover();
    check(!offers(found.voices, "US") && found.voice_errors.at("US").find("offset or size") != std::string::npos,
          "invalid profile sound ranges mask a valid installed archive and explain the rejection");
    invalid_sound[0] = 0;
    write(profile / "pAk/sound.us.pak", invalid_sound);
    check(!offers(discover().voices, "US"), "nonempty audio with an invalid header is excluded");
    fs::remove(profile / "pAk/sound.us.pak");
    const std::vector<uint8_t> bad_reference{1, 2, 3, 4};
    found = installed_language_choices(game, profile, &bad_reference);
    check(!found.embedded_valid && found.text.size() == 1 && found.text_errors.count("EMBEDDED") == 1,
          "unvalidated executable reference prevents text compatibility claims");
    check(offers(found.voices, "US"), "audio validation remains independent of the text reference");
    found = installed_language_choices(game, profile);
    check(!found.embedded_valid && !offers(found.text, "IT"), "missing executable prevents text compatibility claims");
    write(game / "Sacred.exe", reference);
    found = installed_language_choices(game, profile);
    check(!found.embedded_valid && !offers(found.text, "IT"), "unsupported executable is rejected before PE parsing");
    file(game / "PAK/SOUND.PL.PAK");
    file(game / "PAK/sound.pl.pak");
    const bool collision = !fs::equivalent(game / "PAK/SOUND.PL.PAK", game / "PAK/sound.pl.pak");
    check(offers(discover().voices, "PL") != collision, "case collisions are rejected on case-sensitive filesystems");
    fs::remove(scripts / "It/GLOBAL.RES");
    fs::remove(profile_scripts / "it/global.res");
    check(!offers(discover().text, "IT"), "removed language disappears on refresh");
    found = installed_language_choices(root / "missing-game", root / "missing-profile");
    check(found.text.size() == 1 && found.voices.size() == 1, "missing roots retain only fallbacks");
    fs::remove_all(root);
}

void import_languages() {
    namespace fs = std::filesystem;
    const fs::path root = "build/tests/launcher/imports", game = root / "game", profile = root / "profile";
    fs::remove_all(root);
    fs::create_directories(game);
    fs::create_directories(profile / "ScRiPtS/IT");
    const auto reference = text_table();
    auto write = [&](const fs::path& path, const std::vector<uint8_t>& bytes) {
        fs::create_directories(path.parent_path());
        check(
            bool(
                std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size())),
            "import fixture written");
    };
    auto read = [&](const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
    };
    const auto text_source = root / "download.res", sound_source = root / "download.pak";
    auto import_text = [&](const std::string& code, bool replace = false) {
        return import_language_pack(game, profile, text_source, code, LanguagePackKind::text, replace, &reference);
    };
    check(!import_text("IT").imported, "missing source cannot be imported");
    write(text_source, {1, 2, 3, 4});
    check(!import_text("IT").imported, "nonempty corrupt text cannot be imported");
    write(text_source, reference);
    check(!import_text("../IT").imported && !import_text("EMBEDDED").imported,
          "unsafe and reserved language codes are rejected");
    auto result = import_text(" it ");
    const auto text_destination = profile / "ScRiPtS/IT/global.res";
    check(result.imported && result.value == "IT" && read(text_destination) == reference,
          "text import normalizes the code, resolves existing path case and copies the validated bytes");
    check(read(text_source) == reference, "import preserves the source");
    fs::remove(text_source);
    check(read(text_destination) == reference, "imported text remains available after the source is removed");
    auto translated = reference;
    translated[20] = 'B';
    write(text_source, translated);
    result = import_text("IT");
    check(!result.imported && result.needs_replace && read(text_destination) == reference,
          "a validated replacement requires confirmation and leaves the existing pack intact");
    result = import_text("IT", true);
    check(result.imported && read(text_destination) == translated, "confirmed replacement installs the new text");
    write(text_source, {1, 2, 3, 4});
    check(!import_text("IT", true).imported && read(text_destination) == translated,
          "an invalid replacement cannot destroy the existing translation");
    result = import_language_pack(game, profile, text_destination, "IT", LanguagePackKind::text, false, &reference);
    check(result.imported && read(text_destination) == translated, "reimporting the destination itself is harmless");
    write(sound_source, sound_table());
    result = import_language_pack(game, profile, sound_source, "pt-BR", LanguagePackKind::voices);
    check(result.imported && result.value == "PT-BR" && read(profile / "PAK/sound.pt-br.pak") == sound_table(),
          "voice archives are imported independently without requiring a text reference");
    fs::create_directory(profile / "PAK/sound.fr.pak");
    write(profile / "PAK/sound.fr.pak/notes.txt", {'K'});
    result = import_language_pack(game, profile, sound_source, "FR", LanguagePackKind::voices, true);
    check(!result.imported && read(profile / "PAK/sound.fr.pak/notes.txt") == std::vector<uint8_t>{'K'},
          "replacement never removes an unrelated directory at a file destination");
    auto found = installed_language_choices(game, profile, &reference);
    check(offers(found.text, "IT") && offers(found.voices, "PT-BR") && !offers(found.voices, "IT"),
          "successful imports refresh only their own kind of language choices");
    result = import_language_pack(game, game / "profile", sound_source, "US", LanguagePackKind::voices);
    check(!result.imported && !fs::exists(game / "profile"), "imports cannot write into the game installation");
    fs::create_directory(root / "outside");
    fs::create_symlink(fs::absolute(root / "outside"), profile / "ScRiPtS/RU");
    write(text_source, reference);
    check(!import_text("RU").imported && !fs::exists(root / "outside/global.res"),
          "import rejects destination symlink escapes");
    for (const auto& entry : fs::recursive_directory_iterator(profile)) {
        check(entry.path().filename().string().find(".language-import-") != 0, "staging directories are cleaned up");
    }

    fs::remove_all(root);
}

}

int main() {
    installed_languages();
    import_languages();
    {
        namespace fs = std::filesystem;
        const fs::path directory = "build/tests/launcher/save";
        fs::remove_all(directory);
        fs::create_directories(directory / "Settings.cfg");
        std::ofstream(directory / "Settings.cfg/keep") << "existing data";
        SettingsFile file;
        file.set("LANGUAGE", "IT");
        check(!file.save(directory / "Settings.cfg"), "failed settings rename is reported even when cleanup succeeds");
        check(fs::exists(directory / "Settings.cfg/keep"), "failed settings save preserves the existing destination");
        check(!fs::exists(directory / "Settings.cfg.launcher-tmp"), "failed rename cleans up the temporary file");
        fs::remove_all(directory / "Settings.cfg");
        check(file.save(directory / "Settings.cfg"), "settings save succeeds after the destination is repaired");
        SettingsFile back;
        check(back.load(directory / "Settings.cfg") && back.get("LANGUAGE") == "IT", "saved settings read back");
        fs::remove_all(directory);
    }

    { // set() replaces in place, drops duplicates, inserts new keys in sorted order, removes on ""
        SettingsFile file;
        file.parse("AUTOSAVE : 0\r\nFPS_LIMIT : 90\r\nSOUND : 1\r\nFPS_LIMIT : 100\r\n");
        check(file.get("FPS_LIMIT") == "100", "get reads the last line of a key");
        file.set("FPS_LIMIT", "120");
        check(file.text() == "AUTOSAVE : 0\r\nFPS_LIMIT : 120\r\nSOUND : 1\r\n",
              "set replaces the first, drops the rest");
        file.set("LEGACY_UI", "1");
        check(file.text() == "AUTOSAVE : 0\r\nFPS_LIMIT : 120\r\nLEGACY_UI : 1\r\nSOUND : 1\r\n",
              "new key in sorted place");
        file.set("FPS_LIMIT", "");
        check(!file.has("FPS_LIMIT") && file.lines().size() == 3, "\"\" removes the key");
        file.set("ZZZ", "x");
        check(file.lines().back() == "ZZZ : x", "a key after all others goes last");
    }

    { // choices: defaults, equivalent spellings, values from the file that are none of the choices
        const Option& fps = *find_option("FPS_LIMIT");
        check(fps.index_of("") == 0 && fps.index_of("60") == 0, "FPS_LIMIT 60 is the default");
        check(fps.choices[fps.index_of("AUTO")].value == "auto", "auto in any case");
        check(fps.choices[fps.index_of("0120")].value == "120", "numbers compare as numbers");
        check(fps.index_of("100") == fps.choices.size(), "an unknown value is none of the choices");
        const Option& upscale = *find_option("TEXTURE_UPSCALE");
        check(upscale.index_of("1") == 0 && upscale.index_of("0") == 0, "TEXTURE_UPSCALE 0 and 1 are off");
        const Option& pickup = *find_option("AUTO_PICKUP");
        check(pickup.recommended.empty() && pickup.index_of("0") == 0, "AUTO_PICKUP is off unless chosen");
        const Option& portal = *find_option("TOWN_PORTAL");
        check(portal.recommended.empty() && portal.index_of("0") == 0, "TOWN_PORTAL is off unless chosen");
        const Option& kills = *find_option("PERSIST_REGION_KILLS");
        check(kills.recommended.empty() && kills.index_of("0") == 0, "PERSIST_REGION_KILLS is off unless chosen");
        const Option& stash = *find_option("SHARED_STASH");
        check(stash.recommended.empty() && stash.index_of("0") == 0, "SHARED_STASH is off unless chosen");
        const Option& runes = *find_option("QUEST_RUNES");
        check(runes.recommended.empty() && runes.index_of("0") == 0, "QUEST_RUNES is off unless chosen");
        const Option& fixes = *find_option("FIX_BUGS");
        check(fixes.recommended.empty() && fixes.index_of("0") == 0, "FIX_BUGS is off unless chosen");
        const Option& gamepad = *find_option("GAMEPAD");
        check(gamepad.recommended.empty() && gamepad.index_of("0") == 0, "GAMEPAD is off unless chosen");
        for (const auto& option : options()) {
            check(!option.choices.empty() && option.index_of(option.choices[0].value) == 0,
                  "every option's first choice is the default");
        }
    }

    { // text and voice selections are independent and preserve custom language codes
        SettingsFile file;
        file.parse("LANGUAGE : IT\r\nAUDIO_LANGUAGE : US\r\n");
        Option text = *find_option("LANGUAGE"), audio = *find_option("AUDIO_LANGUAGE");
        text.choices.push_back({"IT", "Italian"});
        audio.choices.push_back({"US", "English"});
        check(text.section == Section::language && audio.section == Section::language, "separate language section");
        check(text.choices[text.index_of("it")].label == "Italian", "text selector recognizes Italian");
        check(audio.choices[audio.index_of("us")].label == "English", "voice selector recognizes English");
        check(text.choices[0].label == "Default" && audio.choices[0].label == "Default",
              "independent text and audio fallbacks");
        check(text.index_of("EMBEDDED") == 0 && text.recommended == "EMBEDDED",
              "embedded text has a persistent explicit default");
        file.set("LANGUAGE", "FR");
        check(file.get("AUDIO_LANGUAGE") == "US", "changing text keeps voices");
        file.set("AUDIO_LANGUAGE", "IT");
        check(file.get("LANGUAGE") == "FR", "changing voices keeps text");
        SettingsFile loaded;
        loaded.parse(file.text());
        check(loaded.get("LANGUAGE") == "FR" && loaded.get("AUDIO_LANGUAGE") == "IT", "independent keys survive save");
        file.set("AUDIO_LANGUAGE", "pt-BR");
        check(audio.index_of(file.get("AUDIO_LANGUAGE")) == audio.choices.size(), "custom voice language is retained");
        check(summary(loaded, {0, 0, false}, false) ==
                  "Window, 1024 x 768 (original), 60 FPS, text: French, voices: Italian",
              "summary shows both language choices");
        reset_to_defaults(loaded);
        check(loaded.get("LANGUAGE") == "EMBEDDED" && !loaded.has("AUDIO_LANGUAGE"), "defaults reset both choices");
    }

    { // screen size
        SettingsFile file;
        check(read_screen_size(file, false) == ScreenSize{0, 0, false}, "no keys: original");
        check(read_screen_size(file, true) == ScreenSize{0, 0, true}, "no keys: fit when the launcher says so");
        file.set("HD_WIDTH", "1920");
        check(read_screen_size(file, true) == ScreenSize{0, 0, true}, "one key alone is no size");
        file.set("HD_HEIGHT", "600");
        check(read_screen_size(file, false) == ScreenSize{1920, 720, false}, "raised to the minimum");
        write_screen_size(file, {0, 0, true});
        check(!file.has("HD_WIDTH") && !file.has("HD_HEIGHT"), "fit writes no keys");
        const auto sizes = screen_sizes(1920, 1080, {1700, 960, false});
        check(sizes[0] == ScreenSize{0, 0, false} && sizes[1] == ScreenSize{0, 0, true}, "original and fit first");
        bool has_current = false, too_big = false;
        for (const auto& size : sizes) {
            has_current |= size == ScreenSize{1700, 960, false};
            too_big |= size.width > 1920;
        }

        check(has_current, "the file's size is offered");
        check(!too_big, "no size larger than the display");
        const auto odd = screen_sizes(1512, 982, {0, 0, false});
        check(odd.back() == ScreenSize{1512, 982, false}, "the display's own size is offered");
    }

    { // defaults and summary
        SettingsFile file;
        file.parse(
            "FPS_LIMIT : 120\r\nSHOW_FPS : 1\r\nLEGACY_UI : 1\r\nHD_WIDTH : 1920\r\nHD_HEIGHT : 1080\r\nSOUND : 1\r\n");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look",
              "summary");
        file.set("AUTO_PICKUP", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up",
              "summary with auto pick-up");
        file.set("TOWN_PORTAL", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up, town portal",
              "summary with the town portal");
        file.set("TOWN_PORTAL", "0");
        file.set("QUEST_RUNES", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up, quest runes "
                  "by build",
              "summary with quest runes by build");
        file.set("QUEST_RUNES", "0");
        file.set("PERSIST_REGION_KILLS", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up, kept region "
                  "counters",
              "summary with kept region counters");
        file.set("PERSIST_REGION_KILLS", "0");
        file.set("SHARED_STASH", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up, shared stash",
              "summary with the shared stash");
        file.set("SHARED_STASH", "0");
        file.set("FIX_BUGS", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up, original bugs "
                  "fixed",
              "summary with the original's bugs fixed");
        file.set("FIX_BUGS", "0");
        file.set("GAMEPAD", "1");
        check(summary(file, read_screen_size(file, false), true) ==
                  "Fullscreen, 1920 x 1080, 120 FPS, FPS counter, original Sacred look, auto pick-up, controller",
              "summary with controller");
        reset_to_defaults(file);
        check(file.text() ==
                  "FPS_LIMIT : auto\r\nLANGUAGE : EMBEDDED\r\nRENDER_SCALE : 2\r\nSOUND : 1\r\nTEXTURE_UPSCALE : 2\r\n",
              "defaults: the launcher's recommended values, no screen size, the game's keys kept");
    }

    if (failures) {
        return 1;
    }

    std::puts("launcher settings: ok");
    return 0;
}
