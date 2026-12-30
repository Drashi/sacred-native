#include "localization.h"
#include "loader.h"
#include <algorithm>
#include <fstream>

namespace sacred {
namespace {
uint32_t dword(const std::vector<uint8_t>& bytes, size_t offset) {
    return uint32_t(bytes[offset]) | uint32_t(bytes[offset + 1]) << 8 | uint32_t(bytes[offset + 2]) << 16 |
           uint32_t(bytes[offset + 3]) << 24;
}

uint16_t word(const std::vector<uint8_t>& bytes, size_t offset) {
    return uint16_t(bytes[offset]) | uint16_t(bytes[offset + 1]) << 8;
}

bool invalid(std::string& error, const char* message) {
    error = message;
    return false;
}

bool transform(std::vector<uint8_t>& bytes, bool encode) {
    if (bytes.size() % 2) {
        return false;
    }

    uint16_t previous = 0x45ad;
    for (size_t i = 0; i < bytes.size(); i += 2) {
        const uint16_t input = word(bytes, i), output = input ^ previous;
        previous = encode ? output : input;
        bytes[i] = uint8_t(output);
        bytes[i + 1] = uint8_t(output >> 8);
    }

    return true;
}
}

bool validate_sound_archive(std::istream& file, std::string& error) {
    error.clear();
    file.seekg(0, std::ios::end);
    const auto length = file.tellg();
    // The guest seeks with a signed 32-bit file offset; do not admit an archive it cannot address.
    if (length < 0x100 || length > INT32_MAX) {
        return invalid(error, "invalid sound archive size");
    }

    file.seekg(0);
    std::vector<uint8_t> header(0x100);
    if (!file.read(reinterpret_cast<char*>(header.data()), std::streamsize(header.size())) || header[0] != 'S' ||
        header[1] != 'N' || header[2] != 'D' || header[3] != 1) {
        return invalid(error, "unsupported sound archive header");
    }

    // Slots are IDs in the executable, not an ordered list of only the present samples.
    constexpr uint32_t slots = 50000, directory_bytes = slots * 12, data_begin = 0x100 + directory_bytes;
    if (dword(header, 4) != slots) {
        return invalid(error, "sound slot count differs from Sacred Gold 2.28");
    }

    if (length < data_begin) {
        return invalid(error, "truncated sound archive directory");
    }

    std::vector<uint8_t> directory(directory_bytes);
    if (!file.read(reinterpret_cast<char*>(directory.data()), std::streamsize(directory.size()))) {
        return invalid(error, "sound archive directory read failed");
    }

    unsigned present = 0;
    for (size_t i = 0; i < slots; ++i) {
        const uint32_t flags = dword(directory, i * 12), offset = dword(directory, i * 12 + 4);
        const uint32_t size = dword(directory, i * 12 + 8);
        if (!flags && !offset && !size) {
            continue;
        }

        if ((flags != 32 && flags != 33) || !size || size > 64 * 1024 * 1024 || offset < data_begin ||
            uint64_t(offset) > uint64_t(length) || uint64_t(size) > uint64_t(length) - offset) {
            return invalid(error, "invalid sound sample flags, offset or size");
        }

        ++present;
    }

    if (!present) {
        return invalid(error, "sound archive contains no samples");
    }

    // Both RIFF and MP3 samples occur, including a zero-filled reserved slot in the original archives.
    // Payload decoding stays with Miles; this check validates the container and its addressable ranges.
    return true;
}

bool validate_text_resource(const std::vector<uint8_t>& bytes, std::string& error) {
    error.clear();
    if (bytes.size() < 4 || bytes.size() > localization_size_limit || bytes.size() % 2) {
        return invalid(error, "invalid text resource size");
    }

    const uint32_t count = dword(bytes, 0);
    // Divide before multiplying: neither the directory size nor any offset addition can wrap.
    if (!count || count > (bytes.size() - 4) / 16) {
        return invalid(error, "invalid text record count");
    }

    const size_t directory_end = 4 + size_t(count) * 16;
    std::vector<std::pair<size_t, size_t>> ranges;
    uint32_t previous = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t entry = 4 + i * 16;
        const uint32_t id = dword(bytes, entry), offset = dword(bytes, entry + 4);
        const uint32_t flags = dword(bytes, entry + 8), length = dword(bytes, entry + 12);
        // The guest searches with signed comparisons and reserves -1 for a missing ID.
        if (id > INT32_MAX || (i && id <= previous)) {
            return invalid(error, "text IDs must be unique and ascending signed integers");
        }

        previous = id;
        if (flags != 0 && flags != 1 && flags != 3 && flags != 5) {
            return invalid(error, "unsupported text record flags");
        }

        if (offset % 2 || length % 2 || offset < directory_end - 4 || offset > bytes.size() - 4 ||
            length > bytes.size() - 4 - offset) {
            return invalid(error, "text offset or length is out of bounds");
        }

        const size_t begin = 4 + size_t(offset), end = begin + length;
        if (length) {
            if ((word(bytes, begin) >= 0xdc00 && word(bytes, begin) <= 0xdfff) ||
                (word(bytes, end - 2) >= 0xd800 && word(bytes, end - 2) <= 0xdbff)) {
                return invalid(error, "text range splits a UTF-16 surrogate pair");
            }

            ranges.emplace_back(begin, end);
        }
    }

    // Validate overlapping/shared strings only once, so hostile ranges cannot cause quadratic scanning.
    std::sort(ranges.begin(), ranges.end());
    size_t validated_end = 0;
    for (const auto& range : ranges) {
        const size_t end = range.second;
        for (size_t p = std::max(range.first, validated_end); p < end; p += 2) {
            const uint16_t ch = word(bytes, p);
            if (ch >= 0xd800 && ch <= 0xdbff) {
                if (end - p < 4 || word(bytes, p + 2) < 0xdc00 || word(bytes, p + 2) > 0xdfff) {
                    return invalid(error, "invalid UTF-16 surrogate pair");
                }

                p += 2;
            } else if (ch >= 0xdc00 && ch <= 0xdfff) {
                return invalid(error, "unpaired UTF-16 surrogate");
            }
        }

        validated_end = std::max(validated_end, end);
    }

    // Strings are length-delimited, not necessarily terminated. Preserve padding and trailing data verbatim.
    return true;
}

bool encode_text_resource(std::vector<uint8_t>& bytes) {
    return transform(bytes, true);
}

bool decode_text_resource(std::vector<uint8_t>& bytes) {
    return transform(bytes, false);
}

bool validate_text_translation(const std::vector<uint8_t>& external, const std::vector<uint8_t>& reference,
                               std::string& error) {
    if (!validate_text_resource(reference, error)) {
        return invalid(error, "unsupported embedded text table");
    }

    if (!validate_text_resource(external, error)) {
        return false;
    }

    const uint32_t count = dword(reference, 0);
    if (dword(external, 0) != count) {
        return invalid(error, "text record count differs from the executable");
    }

    for (size_t i = 0; i < count; ++i) {
        const size_t entry = 4 + i * 16;
        if (dword(external, entry) != dword(reference, entry) ||
            dword(external, entry + 8) != dword(reference, entry + 8)) {
            return invalid(error, "text IDs or flags differ from the executable");
        }
    }

    return true;
}

std::vector<uint8_t> prepare_text_resource(std::vector<uint8_t> external, std::vector<uint8_t> embedded,
                                           std::string& error) {
    if (!decode_text_resource(embedded)) {
        error = "unsupported embedded text table";
        return {};
    }

    if (!validate_text_translation(external, embedded, error)) {
        return {};
    }

    encode_text_resource(external);
    return external;
}

bool read_text_resource_file(const std::filesystem::path& path, std::vector<uint8_t>& bytes, std::string& error) {
    bytes.clear();
    error.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return invalid(error, "text resource missing or unreadable");
    }

    const auto size = file.tellg();
    if (size < 4 || size > localization_size_limit || std::streamoff(size) % 2) {
        return invalid(error, "invalid text resource size");
    }

    std::vector<uint8_t> data(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())) ||
        file.peek() != std::char_traits<char>::eof()) {
        return invalid(error, "text resource read failed or size changed");
    }

    bytes = std::move(data);
    return true;
}

bool read_embedded_text_resource(const std::filesystem::path& executable, std::vector<uint8_t>& bytes,
                                 std::string& error) {
    bytes.clear();
    error.clear();
    try {
        Memory memory;
        Loader loader(memory);
        // map_file verifies the existing supported SHA-256 before parsing the PE metadata.
        loader.map_file(executable.string(), sacred_modules.front());
        const auto& module = loader.modules().front();
        const auto [rva, size] = module.directories[2];
        if (size < 16 || size > localization_size_limit) {
            return invalid(error, "invalid PE resource directory size");
        }

        std::vector<uint8_t> directory(size);
        memory.read(module.address(rva, size), directory.data(), directory.size());
        size_t node = 0;
        for (unsigned level = 0; level < 3; ++level) {
            if (node > directory.size() - 16) {
                return invalid(error, "PE resource directory is out of bounds");
            }

            const size_t count = size_t(word(directory, node + 12)) + word(directory, node + 14);
            if (count > (directory.size() - node - 16) / 8) {
                return invalid(error, "truncated PE resource directory");
            }

            bool found = false;
            for (size_t i = 0; i < count; ++i) {
                const size_t entry = node + 16 + i * 8;
                const uint32_t id = dword(directory, entry), next = dword(directory, entry + 4);
                if (!level) {
                    if (!(id & 0x80000000)) {
                        continue;
                    }

                    const size_t name = id & 0x7fffffff;
                    if (name > directory.size() - 2 || word(directory, name) != 6 || directory.size() - name < 14) {
                        continue;
                    }

                    const char* type = "BINARY";
                    bool match = true;
                    for (size_t j = 0; j < 6; ++j) {
                        match &= word(directory, name + 2 + j * 2) == uint16_t(type[j]);
                    }

                    if (!match) {
                        continue;
                    }
                } else if (level == 1 && id != 107) {
                    continue;
                }

                if (bool(next & 0x80000000) != (level < 2)) {
                    return invalid(error, "invalid PE resource directory level");
                }

                node = next & 0x7fffffff;
                found = true;
                break;
            }

            if (!found) {
                return invalid(error, "embedded BINARY/107 text resource is missing");
            }
        }

        if (node > directory.size() - 16) {
            return invalid(error, "PE resource data entry is out of bounds");
        }

        const uint32_t data = dword(directory, node), length = dword(directory, node + 4);
        if (length < 4 || length > localization_size_limit || length % 2) {
            return invalid(error, "invalid embedded text resource size");
        }

        std::vector<uint8_t> reference(length);
        memory.read(module.address(data, length), reference.data(), reference.size());
        if (!decode_text_resource(reference) || !validate_text_resource(reference, error)) {
            return false;
        }

        bytes = std::move(reference);
        return true;
    } catch (const GuestFault& fault) {
        error = fault.what();
        return false;
    }
}
}
