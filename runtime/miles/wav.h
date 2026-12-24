#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace sacred {
struct WavHeader {
    uint32_t file_size = 0, format = 0, rate = 0, align = 0, per_block = 0, data_offset = 0, data_len = 0, samples = 0;
    uint16_t bits = 0, channels = 0;
};
inline constexpr uint32_t wav_size_limit = 64 * 1024 * 1024;
// The reader addresses bytes relative to the image, in guest memory or a host fixture. No read exceeds available
// or the RIFF size, and chunk arithmetic is checked before advancing to the next chunk.
bool read_wav_header(const std::function<void(uint32_t, void*, size_t)>& read, uint32_t available, WavHeader& header);
// Decodes a complete RIFF/WAVE image (PCM, MS-ADPCM, IMA-ADPCM) to interleaved signed 16-bit PCM.
bool decode_wav_s16(const uint8_t* data, size_t size, std::vector<int16_t>& pcm, unsigned& channels, unsigned& rate);
}
