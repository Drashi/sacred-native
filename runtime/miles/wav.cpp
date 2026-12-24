#include "wav.h"
#include <algorithm>
#include <cstring>

#define DR_WAV_NO_STDIO
#define DR_WAV_IMPLEMENTATION
#include <dr_wav.h>

namespace sacred {
bool read_wav_header(const std::function<void(uint32_t, void*, size_t)>& read, uint32_t available, WavHeader& info) {
    info = {};
    if (available < 12) {
        return false;
    }

    uint8_t head[12];
    read(0, head, sizeof head);
    if (std::memcmp(head, "RIFF", 4) || std::memcmp(head + 8, "WAVE", 4)) {
        return false;
    }

    const auto u16 = [](const uint8_t* p) {
        return uint16_t(p[0]) | uint16_t(p[1]) << 8;
    };
    const auto u32 = [](const uint8_t* p) {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    };
    const uint64_t length = uint64_t(u32(head + 4)) + 8;
    if (length < 12 || length > wav_size_limit || length > available) {
        return false;
    }

    info.file_size = uint32_t(length);
    for (uint32_t at = 12; info.file_size - at >= 8;) {
        uint8_t chunk[8];
        read(at, chunk, sizeof chunk);
        const uint32_t size = u32(chunk + 4), body = at + 8;
        if (size > info.file_size - body) {
            return false;
        }

        if (!std::memcmp(chunk, "fmt ", 4)) {
            if (size < 16) {
                return false;
            }

            uint8_t fmt[24]{};
            read(body, fmt, std::min<size_t>(size, sizeof fmt));
            info.format = u16(fmt);
            info.channels = u16(fmt + 2);
            info.rate = u32(fmt + 4);
            info.align = u16(fmt + 12);
            info.bits = u16(fmt + 14);
            info.per_block = size >= 20 ? u16(fmt + 18) : 0;
        } else if (!std::memcmp(chunk, "data", 4)) {
            info.data_offset = body;
            info.data_len = size;
            break;
        }

        const uint64_t next = uint64_t(body) + size + (size & 1);
        if (next > info.file_size) {
            return false;
        }

        at = uint32_t(next);
    }

    if (!info.format || !info.data_offset || !info.channels || !info.rate) {
        return false;
    }

    if (info.format == 1) {
        info.samples = info.data_len / (uint32_t(info.channels) * std::max<uint32_t>(info.bits / 8, 1));
    } else if (info.per_block && info.align) {
        const uint64_t samples = uint64_t(info.data_len / info.align) * info.per_block;
        if (samples > UINT32_MAX) {
            return false;
        }

        info.samples = uint32_t(samples);
    } else {
        return false;
    }

    return true;
}

bool decode_wav_s16(const uint8_t* data, size_t size, std::vector<int16_t>& pcm, unsigned& channels, unsigned& rate) {
    drwav wav;
    if (!drwav_init_memory(&wav, data, size, nullptr)) {
        return false;
    }

    channels = wav.channels;
    rate = wav.sampleRate;
    pcm.assign(size_t(wav.totalPCMFrameCount) * wav.channels, 0);
    const drwav_uint64 got = drwav_read_pcm_frames_s16(&wav, wav.totalPCMFrameCount, pcm.data());
    pcm.resize(size_t(got) * wav.channels);
    drwav_uninit(&wav);
    return true;
}
}
