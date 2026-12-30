#pragma once
#include "language.h"
#include <cstdint>
#include <filesystem>
#include <istream>
#include <string>
#include <vector>

namespace sacred {
constexpr uint32_t localization_size_limit = 64 * 1024 * 1024;
// Shared by the launcher and the runtime: no guest execution or asset modification.
bool validate_sound_archive(std::istream& file, std::string& error);
bool validate_text_resource(const std::vector<uint8_t>& bytes, std::string& error);
bool validate_text_translation(const std::vector<uint8_t>& external, const std::vector<uint8_t>& reference,
                               std::string& error);
bool read_text_resource_file(const std::filesystem::path& path, std::vector<uint8_t>& bytes, std::string& error);
// Loads only the supported executable's PE data, then decodes and validates BINARY/107. Never executes guest code.
bool read_embedded_text_resource(const std::filesystem::path& executable, std::vector<uint8_t>& bytes,
                                 std::string& error);
bool encode_text_resource(std::vector<uint8_t>& bytes);
bool decode_text_resource(std::vector<uint8_t>& bytes);
std::vector<uint8_t> prepare_text_resource(std::vector<uint8_t> external, std::vector<uint8_t> embedded,
                                           std::string& error);
}
