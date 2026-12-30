#include "runtime/miles/wav.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

using namespace sacred;
static unsigned checks;
static void check(bool valid, const char* message) {
    ++checks;
    if (!valid) {
        throw std::runtime_error(message);
    }
}

static void put(std::vector<uint8_t>& bytes, size_t at, uint32_t value, unsigned width = 4) {
    for (unsigned i = 0; i < width; ++i) {
        bytes.at(at + i) = uint8_t(value >> (i * 8));
    }
}

static std::vector<uint8_t> pcm() {
    std::vector<uint8_t> bytes(48);
    std::memcpy(bytes.data(), "RIFF", 4);
    put(bytes, 4, uint32_t(bytes.size() - 8));
    std::memcpy(bytes.data() + 8, "WAVEfmt ", 8);
    put(bytes, 16, 16);
    put(bytes, 20, 1, 2);
    put(bytes, 22, 1, 2);
    put(bytes, 24, 22050);
    put(bytes, 28, 44100);
    put(bytes, 32, 2, 2);
    put(bytes, 34, 16, 2);
    std::memcpy(bytes.data() + 36, "data", 4);
    put(bytes, 40, 4);
    return bytes;
}

static bool parse(const std::vector<uint8_t>& bytes, WavHeader& info) {
    unsigned reads = 0;
    return read_wav_header(
        [&](uint32_t at, void* out, size_t size) {
            check(++reads <= 16, "WAV parsing must make bounded progress");
            check(at <= bytes.size() && size <= bytes.size() - at, "WAV header read exceeds the input");
            std::memcpy(out, bytes.data() + at, size);
        },
        uint32_t(bytes.size()), info);
}

int main() {
    try {
        WavHeader info;
        const auto valid = pcm();
        check(parse(valid, info), "PCM WAV accepted");
        check(info.file_size == 48 && info.format == 1 && info.channels == 1 && info.rate == 22050 && info.bits == 16 &&
                  info.align == 2 && info.data_offset == 44 && info.data_len == 4 && info.samples == 2,
              "PCM metadata matches the known header");
        for (size_t size = 0; size < valid.size(); ++size) {
            check(!parse(std::vector<uint8_t>(valid.begin(), valid.begin() + size), info), "truncated WAV rejected");
        }

        auto bad = [&](size_t at, uint32_t value, unsigned width = 4) {
            auto bytes = valid;
            put(bytes, at, value, width);
            check(!parse(bytes, info), "invalid WAV field rejected");
        };
        bad(0, 0);
        bad(4, UINT32_MAX);
        bad(4, wav_size_limit);
        bad(4, 3);
        bad(16, 15);
        bad(16, UINT32_MAX - 7);
        bad(22, 0, 2);
        bad(24, 0);
        bad(40, UINT32_MAX);

        auto padded = valid;
        const std::vector<uint8_t> junk{'J', 'U', 'N', 'K', 1, 0, 0, 0, 'x', 0};
        padded.insert(padded.begin() + 12, junk.begin(), junk.end());
        put(padded, 4, uint32_t(padded.size() - 8));
        check(parse(padded, info) && info.data_offset == 54, "unknown odd-sized chunk and padding are skipped");
        put(padded, 16, UINT32_MAX - 7);
        check(!parse(padded, info), "overflowing unknown chunk is rejected without looping");

        auto adpcm = valid;
        adpcm.insert(adpcm.begin() + 36, 4, 0);
        put(adpcm, 4, uint32_t(adpcm.size() - 8));
        put(adpcm, 16, 20);
        put(adpcm, 20, 2, 2);
        put(adpcm, 32, 4, 2);
        put(adpcm, 34, 4, 2);
        put(adpcm, 36, 2, 2);
        put(adpcm, 38, 6, 2);
        check(parse(adpcm, info) && info.format == 2 && info.samples == 6, "ADPCM block metadata accepted");
        put(adpcm, 32, 0, 2);
        check(!parse(adpcm, info), "ADPCM zero block alignment rejected");
        adpcm.resize(48 + 70000);
        put(adpcm, 4, uint32_t(adpcm.size() - 8));
        put(adpcm, 44, 70000);
        put(adpcm, 32, 1, 2);
        put(adpcm, 38, UINT16_MAX, 2);
        check(!parse(adpcm, info), "ADPCM sample count overflow rejected");
        std::printf("WAV_HEADER_PASS checks=%u\n", checks);
        return 0;
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        return 1;
    }
}
