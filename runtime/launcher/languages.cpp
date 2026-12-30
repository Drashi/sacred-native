#include "settings.h"
#include "../process/localization.h"
#include <algorithm>
#include <fstream>
#include <random>
#include <set>

namespace sacred::launcher {
namespace {
std::string lower(std::string text) {
    for (char& ch : text) {
        if (ch >= 'A' && ch <= 'Z') {
            ch += 'a' - 'A';
        }
    }

    return text;
}

// Resolve one path component like Startup does: any case collision makes the path unusable.
std::filesystem::path child(const std::filesystem::path& root, const std::string& name, bool& blocked) {
    std::filesystem::path found;
    std::error_code error;
    for (std::filesystem::directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
        if (lower(it->path().filename().string()) == lower(name)) {
            if (!found.empty()) {
                blocked = true;
                return {};
            }

            found = it->path();
        }
    }

    blocked |= bool(error);
    return found;
}

bool inside(const std::filesystem::path& root, const std::filesystem::path& path) {
    std::error_code error;
    const auto canonical = std::filesystem::weakly_canonical(path, error);
    if (error) {
        return false;
    }

    const auto relative = canonical.lexically_relative(root);
    return !relative.empty() && *relative.begin() != "..";
}

enum class Presence { missing, readable, unreadable, blocked };
struct LanguageFile {
    Presence presence;
    std::filesystem::path path;
    std::string error;
};
LanguageFile language_file(const std::filesystem::path& base, const std::vector<std::string>& parts) {
    std::error_code error;
    if (base.empty() || !std::filesystem::is_directory(base, error)) {
        return {Presence::missing, {}, {}};
    }

    const auto root = std::filesystem::canonical(base, error);
    if (error) {
        return {Presence::blocked, {}, "Cannot resolve the game/profile folder"};
    }

    auto path = root;
    for (const auto& part : parts) {
        if (!std::filesystem::is_directory(path, error)) {
            return {error ? Presence::blocked : Presence::missing, path, error ? "Cannot read the language path" : ""};
        }

        bool blocked = false;
        path = child(path, part, blocked);
        if (blocked) {
            return {Presence::blocked, path, "Unreadable or case-colliding language path"};
        }

        if (path.empty()) {
            return {Presence::missing, {}, {}};
        }

        if (!inside(root, path)) {
            return {Presence::blocked, path, "Language path escapes its game/profile folder"};
        }
    }

    if (!std::filesystem::is_regular_file(path, error) || !std::filesystem::file_size(path, error) || error) {
        return {Presence::unreadable, path, "Language file is empty, unreadable or not a regular file"};
    }

    return std::ifstream(path, std::ios::binary)
               ? LanguageFile{Presence::readable, path, {}}
               : LanguageFile{Presence::unreadable, path, "Cannot read the language file"};
}

LanguageFile selected_language_file(const std::filesystem::path& game, const std::filesystem::path& profile,
                                    const std::vector<std::string>& path) {
    const auto asset = language_file(game, path);
    if (asset.presence == Presence::blocked) {
        return asset;
    }

    const auto overlay = language_file(profile, path);
    return overlay.presence == Presence::missing ? asset : overlay;
}

std::set<std::string> language_codes(const std::filesystem::path& base) {
    std::set<std::string> codes;
    std::error_code error;
    if (base.empty() || !std::filesystem::is_directory(base, error)) {
        return codes;
    }

    const auto root = std::filesystem::canonical(base, error);
    if (error) {
        return codes;
    }

    for (const std::string kind : {"scripts", "PAK"}) {
        bool blocked = false;
        const auto directory = child(root, kind, blocked);
        if (blocked || directory.empty() || !inside(root, directory)) {
            continue;
        }

        for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
            std::string name = lower(it->path().filename().string());
            if (kind == "PAK") {
                if (name.size() <= 10 || name.substr(0, 6) != "sound." || name.substr(name.size() - 4) != ".pak") {
                    continue;
                }

                name = name.substr(6, name.size() - 10);
            }

            const auto code = normalize_language(name);
            if (!code.empty()) {
                codes.insert(code);
            }
        }

        error.clear();
    }

    return codes;
}
std::string language_label(const std::string& value) {
    for (const auto& name : language_names()) {
        if (lower(value) == lower(name.value)) {
            return name.label;
        }
    }

    return value;
}
}

const std::vector<Choice>& language_names() {
    static const std::vector<Choice> names = {{"US", "English"},   {"DE", "German"},   {"FR", "French"},
                                              {"SP", "Spanish"},   {"IT", "Italian"},  {"PL", "Polish"},
                                              {"HU", "Hungarian"}, {"JP", "Japanese"}, {"VC", "VC"},
                                              {"RU", "Russian"},   {"CZ", "Czech"}};
    return names;
}

LanguageChoices installed_language_choices(const std::filesystem::path& game, const std::filesystem::path& profile,
                                           const std::vector<uint8_t>* reference) {
    LanguageChoices result;
    result.text = find_option("LANGUAGE")->choices;
    result.voices = find_option("AUDIO_LANGUAGE")->choices;
    std::vector<uint8_t> loaded_reference;
    std::string reference_error;
    if (reference) {
        result.embedded_valid = validate_text_resource(*reference, reference_error);
    } else {
        const auto executable = selected_language_file(game, {}, {"Sacred.exe"});
        result.embedded_valid = executable.presence == Presence::readable &&
                                read_embedded_text_resource(executable.path, loaded_reference, reference_error);
        reference = &loaded_reference;
    }

    if (!result.embedded_valid) {
        result.text_errors["EMBEDDED"] =
            reference_error.empty() ? "Supported Sacred.exe reference is unavailable" : reference_error;
    }

    auto codes = language_codes(game);
    const auto profile_codes = language_codes(profile);
    codes.insert(profile_codes.begin(), profile_codes.end());
    auto valid_sound = [&](const LanguageFile& candidate, const std::string& code) {
        if (candidate.presence == Presence::missing) {
            return false;
        }

        std::string error = candidate.error;
        if (candidate.presence == Presence::readable) {
            std::ifstream file(candidate.path, std::ios::binary);
            if (validate_sound_archive(file, error)) {
                return true;
            }
        }

        result.voice_errors[code] = error.empty() ? "Cannot read the sound archive" : error;
        return false;
    };
    const auto installed = selected_language_file(game, profile, {"PAK", "sound.pak"});
    result.installed_audio_valid = valid_sound(installed, "");
    if (installed.presence == Presence::missing) {
        result.voice_errors[""] = "Installed sound.pak is unavailable";
    }

    for (const auto& code : codes) {
        std::string value = code;
        for (char& ch : value) {
            if (ch >= 'a' && ch <= 'z') {
                ch += 'A' - 'a';
            }
        }

        const Choice choice{value, language_label(value)};
        if (code != "embedded") {
            const auto candidate = selected_language_file(game, profile, {"scripts", code, "global.res"});
            if (candidate.presence != Presence::missing) {
                std::vector<uint8_t> bytes;
                std::string error = candidate.error;
                if (candidate.presence == Presence::readable && result.embedded_valid &&
                    read_text_resource_file(candidate.path, bytes, error) &&
                    validate_text_translation(bytes, *reference, error)) {
                    result.text.push_back(choice);
                } else {
                    if (candidate.presence == Presence::readable && !result.embedded_valid) {
                        error = "Cannot validate against this game executable";
                    }

                    result.text_errors[value] = error.empty() ? "Cannot read the text resource" : error;
                }
            }
        }

        if (valid_sound(selected_language_file(game, profile, {"PAK", "sound." + code + ".pak"}), value)) {
            result.voices.push_back(choice);
        }
    }

    for (auto* list : {&result.text, &result.voices}) {
        std::sort(list->begin() + 1, list->end(), [](const Choice& a, const Choice& b) { return a.label < b.label; });
    }

    return result;
}

LanguageImportResult import_language_pack(const std::filesystem::path& game, const std::filesystem::path& profile,
                                          const std::filesystem::path& source, const std::string& language,
                                          LanguagePackKind kind, bool replace, const std::vector<uint8_t>* reference) {
    namespace fs = std::filesystem;
    LanguageImportResult result;
    const auto code = normalize_language(language);
    if (code.empty() || (kind == LanguagePackKind::text && code == "embedded")) {
        result.message = "Choose a language, or enter a safe code of 2 to 15 characters.";
        return result;
    }

    result.value = code;
    for (char& ch : result.value) {
        if (ch >= 'a' && ch <= 'z') {
            ch += 'A' - 'a';
        }
    }

    struct Staging {
        fs::path path;
        bool installed = false;
        ~Staging() {
            std::error_code error;
            if (!path.empty()) {
                // An interrupted rollback must never erase the user's previous pack.
                if (!installed && (fs::exists(path / "previous", error) || error)) {
                    return;
                }

                fs::remove_all(path, error);
            }
        }
    } staging;
    try {
        if (profile.empty() || source.empty()) {
            result.message = "Choose a source file first.";
            return result;
        }

        const auto install = fs::weakly_canonical(fs::absolute(game));
        const auto root = fs::weakly_canonical(fs::absolute(profile));
        const auto relative = root.lexically_relative(install);
        if (relative.empty() || *relative.begin() != "..") {
            result.message = "The language profile must be outside the game installation.";
            return result;
        }

        std::vector<uint8_t> loaded_reference;
        if (kind == LanguagePackKind::text && !reference) {
            const auto executable = language_file(game, {"Sacred.exe"});
            if (executable.presence != Presence::readable ||
                !read_embedded_text_resource(executable.path, loaded_reference, result.message)) {
                if (result.message.empty()) {
                    result.message = "The supported Sacred.exe is required to validate this translation.";
                }

                return result;
            }

            reference = &loaded_reference;
        }

        auto validate = [&](const fs::path& path) {
            if (!fs::is_regular_file(path)) {
                result.message = "The selected source is not a regular file.";
                return false;
            }

            if (kind == LanguagePackKind::voices) {
                std::ifstream file(path, std::ios::binary);
                return validate_sound_archive(file, result.message);
            }

            std::vector<uint8_t> bytes;
            return read_text_resource_file(path, bytes, result.message) &&
                   validate_text_translation(bytes, *reference, result.message);
        };
        if (!validate(source)) {
            return result;
        }

        fs::create_directories(root);
        std::vector<std::string> parts;
        if (kind == LanguagePackKind::text) {
            parts = {"scripts", code, "global.res"};
        } else {
            parts = {"PAK", "sound." + code + ".pak"};
        }

        auto destination = root;
        for (size_t i = 0; i < parts.size(); ++i) {
            bool blocked = false;
            const auto found = child(destination, parts[i], blocked);
            if (blocked) {
                result.message = "The destination has an unreadable or case-colliding path.";
                return result;
            }

            destination = found.empty() ? destination / parts[i] : found;
            if (!inside(root, destination) || fs::is_symlink(fs::symlink_status(destination))) {
                result.message = "Import destination is a symlink or escapes the profile.";
                return result;
            }

            if (i + 1 < parts.size()) {
                fs::create_directories(destination);
            }
        }

        if (fs::exists(destination)) {
            if (!fs::is_regular_file(destination)) {
                result.message = "The destination exists with the wrong file type; it has been left unchanged.";
                return result;
            }

            if (fs::equivalent(source, destination)) {
                result.imported = true;
                result.message = "This language pack is already imported.";
                return result;
            }

            if (!replace) {
                result.needs_replace = true;
                result.message = "A pack for this language already exists. Replace it with the selected pack?";
                return result;
            }
        }

        std::random_device random;
        for (unsigned attempt = 0; attempt < 16; ++attempt) {
            const auto path = destination.parent_path() / (".language-import-" + std::to_string(random()));
            if (fs::create_directory(path)) {
                staging.path = path;
                break;
            }
        }

        if (staging.path.empty()) {
            result.message = "Cannot create a temporary import directory.";
            return result;
        }

        const auto prepared = staging.path / "pack", previous = staging.path / "previous";
        fs::copy_file(source, prepared);

        // Validate the private copy too: the source may have changed while a large archive was being copied.
        if (!validate(prepared)) {
            return result;
        }

        if (fs::exists(destination)) {
            if (!replace) {
                result.message = "A language pack appeared during import. Try again to review its replacement.";
                return result;
            }

            fs::rename(destination, previous);
        }

        try {
            fs::rename(prepared, destination);
        } catch (...) {
            if (fs::exists(previous)) {
                std::error_code error;
                fs::rename(previous, destination, error);
                if (error) {
                    result.message = "Import failed. The previous pack is preserved at " + previous.string();
                    staging.path.clear();
                    return result;
                }
            }

            throw;
        }

        staging.installed = true;
        result.imported = true;
        result.message = "Language pack imported. Restart the game to apply changes.";
    } catch (const fs::filesystem_error& error) {
        result.message = error.what();
    }

    return result;
}

}
