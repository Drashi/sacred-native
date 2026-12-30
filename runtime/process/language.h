#pragma once
#include <string>

namespace sacred {
// Original language codes are two letters (US, DE, SP, ...). Longer safe names are also accepted.
inline std::string normalize_language(const std::string& language) {
    const size_t first = language.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }

    const size_t length = language.find_last_not_of(" \t\r\n") - first + 1;
    if (length < 2 || length > 15) {
        return {};
    }

    std::string result = language.substr(first, length);
    for (size_t i = 0; i < result.size(); ++i) {
        char& ch = result[i];
        if (ch >= 'A' && ch <= 'Z') {
            ch += 'a' - 'A';
        }

        if (!(ch >= 'a' && ch <= 'z') && !(i && ((ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))) {
            return {};
        }
    }

    return result;
}
}
