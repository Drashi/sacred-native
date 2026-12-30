#include "localization.h"
#include "startup.h"
#include <fstream>

namespace sacred {
std::string localization_path(const std::string& language) {
    const std::string code = normalize_language(language);
    return code.empty() || code == "embedded" ? std::string{} : "scripts/" + code + "/global.res";
}

std::string localized_sound_path(const std::string& language) {
    const std::string code = normalize_language(language);
    return code.empty() ? std::string{} : "PAK/sound." + code + ".pak";
}

bool select_localized_sound(Startup& files, const LocalizationOptions& options) {
    auto note = [&](const std::string& message) {
        if (options.log) {
            options.log("LOCALIZATION_AUDIO " + message);
        }
    };
    const std::string path = localized_sound_path(options.language);
    if (path.empty()) {
        note("language unset or invalid; using installed sound.pak");
        return false;
    }

    try {
        const auto resolved = files.read_path(path);
        std::ifstream file(resolved, std::ios::binary);
        if (!file) {
            note("resource=" + resolved.string() + " missing or unreadable; using installed sound.pak");
            return false;
        }

        std::string error;
        if (!validate_sound_archive(file, error)) {
            note("resource=" + resolved.string() + " validation failed: " + error + "; using installed sound.pak");
            return false;
        }

        files.replace_file("PAK/sound.pak", resolved);
        note("language=" + normalize_language(options.language) + " validated resource=" + resolved.string());
        return true;
    } catch (const std::filesystem::filesystem_error& error) {
        note(std::string("filesystem error: ") + error.what() + "; using installed sound.pak");
    } catch (const GuestFault& error) {
        note(std::string("path rejected: ") + error.what() + "; using installed sound.pak");
    }

    return false;
}

std::vector<uint8_t> load_localization(Startup& files, const LocalizationOptions& options,
                                       const std::vector<uint8_t>& embedded) {
    auto note = [&](const std::string& message) {
        if (options.log) {
            options.log("LOCALIZATION " + message);
        }
    };
    const std::string code = normalize_language(options.language);
    if (code.empty() || code == "embedded") {
        note("language unset, invalid or EMBEDDED; using embedded text");
        return {};
    }

    note("language=" + code);
    try {
        const auto path = files.read_path(localization_path(code));
        note("resource=" + path.string());
        std::vector<uint8_t> bytes;
        std::string error;
        if (!read_text_resource_file(path, bytes, error)) {
            note(error + "; using embedded text");
            return {};
        }

        bytes = prepare_text_resource(std::move(bytes), embedded, error);
        if (bytes.empty()) {
            note("validation failed: " + error + "; using embedded text");
        } else {
            note("validated external text bytes=" + std::to_string(bytes.size()));
        }

        return bytes;
    } catch (const std::filesystem::filesystem_error& error) {
        note(std::string("filesystem error: ") + error.what() + "; using embedded text");
    } catch (const GuestFault& error) {
        note(std::string("path rejected: ") + error.what() + "; using embedded text");
    }

    return {};
}
}
