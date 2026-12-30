#pragma once
#include "../process/localization.h"
#include <cstdint>
#include <functional>
#include <istream>
#include <string>
#include <vector>

namespace sacred {
class Startup;
struct LocalizationOptions {
    std::string language;
    std::function<void(const std::string&)> log;
};
std::string localization_path(const std::string& language);
std::string localized_sound_path(const std::string& language);
// Install a read-only filesystem replacement before any guest initializer can open the audio archive.
bool select_localized_sound(Startup& files, const LocalizationOptions& options);
std::vector<uint8_t> load_localization(Startup& files, const LocalizationOptions& options,
                                       const std::vector<uint8_t>& embedded);
}
