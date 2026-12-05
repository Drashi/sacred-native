#include "native_walk.h"
#include "control.h"
#include "x86.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sacred {
namespace {
enum class Mode { off, on, verify };
struct Stats {
    unsigned long runs = 0, clean = 0, page_mismatch = 0, register_mismatch = 0, failed = 0, declined = 0;
};

// One replaced function: its entry, its switch (read once) and its verify counts.
struct Native {
    uint32_t entry;
    const char* variable;
    Mode mode = Mode::on;
    unsigned every = 1;
    unsigned long calls = 0;
    bool read = false;
    Stats stats;
    void (*paths)(FILE*) = nullptr;
    Native(uint32_t e, const char* v) : entry(e), variable(v) {}
};

Native g_native[native_count] = {
    {0x0062ae90u, "SACRED_TILE_ROW"},   // cWorldView::renderTileRow
    {0x00628d50u, "SACRED_SPRITE_ADD"}, // the sprite batcher's quad add
};

Native& native_of(int id) {
    Native& n = g_native[id];
    if (!n.read) {
        n.read = true;
        const char* v = std::getenv(n.variable);
        if (!v || !*v || !std::strcmp(v, "1")) {
            n.mode = Mode::on;
        } else if (!std::strcmp(v, "0")) {
            n.mode = Mode::off;
        } else if (!std::strncmp(v, "verify", 6)) {
            n.mode = Mode::verify;
            if (v[6] == ':') {
                n.every = unsigned(std::strtoul(v + 7, nullptr, 10));
                n.every = n.every ? n.every : 1;
            }
        } else {
            std::fprintf(stderr, "%s=%s not understood: on\n", n.variable, v);
        }

        std::fprintf(stderr, "%s %s\n", n.variable, n.mode == Mode::off ? "off" : n.mode == Mode::on ? "on" : "verify");
    }

    return n;
}

// ---------------------------------------------------------------------------------------------- verification
struct Range {
    uint32_t begin, end;
};

bool excluded_at(const std::vector<Range>& excluded, uint32_t a) {
    for (const Range& e : excluded) {
        if (a >= e.begin && a < e.end) {
            return true;
        }
    }

    return false;
}

uint64_t page_hash(const uint8_t* page) {
    uint64_t h = 0x9e3779b97f4a7c15ull;
    for (size_t i = 0; i < Memory::page_size; i += 8) {
        uint64_t w;
        std::memcpy(&w, page + i, 8);
        h = (h ^ w) * 0xff51afd7ed558ccdull;
        h ^= h >> 29;
    }

    return h;
}

// Hashes of every committed readable guest page, the excluded bytes taken as zero.
std::vector<std::pair<uint32_t, uint64_t>> hash_pages(Memory& m, const std::vector<Range>& excluded) {
    std::vector<std::pair<uint32_t, uint64_t>> out;
    const uint8_t* table = m.access_table();
    const uint8_t* base = reinterpret_cast<const uint8_t*>(m.host_address(0));
    uint8_t copy[Memory::page_size];
    for (uint64_t page = 0x10000 / Memory::page_size; page < Memory::size / Memory::page_size; ++page) {
        if ((table[page] & (Memory::committed | Read)) != (Memory::committed | Read)) {
            continue;
        }

        const uint32_t a = uint32_t(page * Memory::page_size);
        bool whole = false, part = false;
        for (const Range& e : excluded) {
            if (e.begin <= a && uint64_t(e.end) >= uint64_t(a) + Memory::page_size) {
                whole = true;
            } else if (e.begin < a + Memory::page_size && e.end > a) {
                part = true;
            }
        }

        if (whole) {
            continue;
        }

        if (part) {
            std::memcpy(copy, base + a, Memory::page_size);
            for (uint32_t o = 0; o < Memory::page_size; ++o) {
                if (excluded_at(excluded, a + o)) {
                    copy[o] = 0;
                }
            }

            out.emplace_back(a, page_hash(copy));
        } else {
            out.emplace_back(a, page_hash(base + a));
        }
    }

    return out;
}

bool write_all(int fd, const void* data, size_t bytes) {
    const char* p = static_cast<const char*>(data);
    while (bytes) {
        const ssize_t n = write(fd, p, bytes);
        if (n <= 0) {
            return false;
        }

        p += n, bytes -= size_t(n);
    }

    return true;
}

bool read_all(int fd, void* data, size_t bytes, int timeout_ms) {
    char* p = static_cast<char*>(data);
    while (bytes) {
        pollfd f{fd, POLLIN, 0};
        if (poll(&f, 1, timeout_ms) <= 0) {
            return false;
        }

        const ssize_t n = read(fd, p, bytes);
        if (n <= 0) {
            return false;
        }

        p += n, bytes -= size_t(n);
    }

    return true;
}

// The file offsets of this process's descriptors: the child shares them (fork shares open file descriptions), and
// the original reads files on a record cache miss. They are put back before the native walk runs.
std::vector<std::pair<int, off_t>> file_offsets() {
    std::vector<std::pair<int, off_t>> out;
    rlimit limit{};
    const int top = getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < 4096 ? int(limit.rlim_cur) : 4096;
    for (int fd = 0; fd < top; ++fd) {
        const off_t at = lseek(fd, 0, SEEK_CUR);
        if (at >= 0) {
            out.emplace_back(fd, at);
        }
    }

    return out;
}

struct Result {
    int ok = 0; // 1 the call returned, 0 it did not (a transfer, a fault)
    X86 cpu{};
};

// The walk, or the generated code where it declines.
bool plain(Control& k, const Native& fn, NativeWalk walk) {
    const int done = walk(&k.cpu);
    if (done == 0) {
        k.cpu.eip = fn.entry;
        return k.run_call();
    }

    return done > 0;
}

// The generated code in a forked child, the walk here, from the same state; then the comparison.
bool verify(Control& k, Native& fn, NativeWalk walk) {
    Stats& vs = fn.stats;
    const char* const name = fn.variable;
    const X86 entry = k.cpu;
    const uint32_t esp = entry.r[R_ESP], ret = k.memory.load32(esp);
    std::vector<Range> excluded;
    excluded.push_back({k.memory.load32(entry.fs_base + 8) & ~(Memory::page_size - 1), esp}); // dead stack
    int down[2], up[2];
    if (pipe(down)) {
        return plain(k, fn, walk);
    }

    if (pipe(up)) {
        close(down[0]);
        close(down[1]);
        return plain(k, fn, walk);
    }

    const auto offsets = file_offsets();
    std::fflush(stderr);
    const pid_t child = fork();
    if (child == 0) {
        close(down[1]);
        close(up[0]);
        k.no_yield = true;
        Result result;
        try {
            k.cpu.eip = fn.entry;
            result.ok = k.run_call() ? 1 : 0;
            k.memory.store32(esp, ret); // run_call leaves its sentinel in the slot; the CALL left this
        } catch (...) {
            result.ok = 0;
        }

        result.cpu = k.cpu;
        auto pages = hash_pages(k.memory, excluded);
        const uint64_t n = pages.size();
        write_all(up[1], &result, sizeof result);
        write_all(up[1], &n, sizeof n);
        write_all(up[1], pages.data(), n * sizeof pages[0]);
        // Then the contents of the pages the parent asks for, until it closes the pipe.
        uint32_t a;
        while (read_all(down[0], &a, 4, 60000)) {
            write_all(up[1], reinterpret_cast<const void*>(k.memory.host_address(a)), Memory::page_size);
        }

        _exit(0);
    }

    close(down[0]);
    close(up[1]);
    if (child < 0) {
        close(down[1]);
        close(up[0]);
        return plain(k, fn, walk);
    }

    // The child's answer first: it is done with the files before this process touches them.
    Result theirs;
    uint64_t n = 0;
    std::vector<std::pair<uint32_t, uint64_t>> other;
    bool got = read_all(up[0], &theirs, sizeof theirs, 30000) && read_all(up[0], &n, sizeof n, 30000) && n < (1u << 24);
    if (got) {
        other.resize(n);
        got = read_all(up[0], other.data(), n * sizeof other[0], 30000);
    }

    for (const auto& [fd, at] : offsets) {
        lseek(fd, at, SEEK_SET);
    }

    ++vs.runs;
    const bool keep = k.no_yield;
    k.no_yield = true;
    const int done = walk(&k.cpu);
    k.no_yield = keep;
    bool completed = done > 0;
    if (done == 0) {
        ++vs.declined;
        k.cpu.eip = fn.entry;
        completed = k.run_call();
        k.memory.store32(esp, ret); // as in the child: the slot holds the CALL's return address, not the sentinel
    }

    const X86 mine = k.cpu;
    auto pages = hash_pages(k.memory, excluded);
    if (!got || !theirs.ok || done < 0) {
        ++vs.failed;
        std::fprintf(stderr, "%s_VERIFY run=%lu not compared (%s)\n", name, vs.runs,
                     !got         ? "no answer from the child"
                     : !theirs.ok ? "the original did not return"
                                  : "a transfer");
    } else {
        std::string bad;
        static const char* const names[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
        char line[128];
        for (int r = 0; r < 8; ++r) {
            if (mine.r[r] != theirs.cpu.r[r]) {
                std::snprintf(line, sizeof line, " %s=%08x/%08x", names[r], mine.r[r], theirs.cpu.r[r]);
                bad += line;
            }
        }

        if (mine.eip != theirs.cpu.eip) {
            std::snprintf(line, sizeof line, " eip=%08x/%08x", mine.eip, theirs.cpu.eip);
            bad += line;
        }

        const auto flags = [](const X86& x) {
            return x.eflags_cf | x.eflags_zf << 1 | x.eflags_sf << 2 | x.eflags_of << 3 | x.eflags_pf << 4 |
                   x.eflags_af << 5 | x.eflags_df << 6;
        };
        if (flags(mine) != flags(theirs.cpu)) {
            std::snprintf(line, sizeof line, " flags=%02x/%02x", flags(mine), flags(theirs.cpu));
            bad += line;
        }

        if (mine.fpu_cw != theirs.cpu.fpu_cw || mine.fpu_tag != theirs.cpu.fpu_tag ||
            mine.fpu_top != theirs.cpu.fpu_top || (mine.fpu_sw & 0x473fu) != (theirs.cpu.fpu_sw & 0x473fu) ||
            mine.fpu_pending != theirs.cpu.fpu_pending) {
            std::snprintf(line, sizeof line, " x87 cw=%04x/%04x sw=%04x/%04x tag=%04x/%04x top=%u/%u", mine.fpu_cw,
                          theirs.cpu.fpu_cw, mine.fpu_sw, theirs.cpu.fpu_sw, mine.fpu_tag, theirs.cpu.fpu_tag,
                          mine.fpu_top, theirs.cpu.fpu_top);
            bad += line;
        }

        std::vector<uint32_t> differing;
        size_t i = 0, j = 0;
        unsigned only = 0;
        while (i < pages.size() || j < other.size()) {
            if (j == other.size() || (i < pages.size() && pages[i].first < other[j].first)) {
                ++only, ++i;
            } else if (i == pages.size() || other[j].first < pages[i].first) {
                ++only, ++j;
            } else {
                if (pages[i].second != other[j].second) {
                    differing.push_back(pages[i].first);
                }

                ++i, ++j;
            }
        }

        if (!bad.empty()) {
            ++vs.register_mismatch;
            std::fprintf(stderr, "%s_VERIFY run=%lu registers native/original:%s\n", name, vs.runs, bad.c_str());
        }

        if (!differing.empty() || only) {
            ++vs.page_mismatch;
            std::fprintf(stderr, "%s_VERIFY run=%lu pages=%zu differing=%zu committed_in_one_only=%u\n", name, vs.runs,
                         pages.size(), differing.size(), only);
            std::vector<uint8_t> page(Memory::page_size);
            unsigned shown = 0;
            for (size_t d = 0; d < differing.size() && d < 8; ++d) {
                const uint32_t a = differing[d];
                std::fprintf(stderr, "%s_VERIFY  page %08x\n", name, a);
                if (!write_all(down[1], &a, 4) || !read_all(up[0], page.data(), page.size(), 30000)) {
                    break;
                }

                const uint8_t* here = reinterpret_cast<const uint8_t*>(k.memory.host_address(a));
                for (uint32_t o = 0; o < Memory::page_size && shown < 32; o += 4) {
                    uint32_t x, y;
                    std::memcpy(&x, here + o, 4);
                    std::memcpy(&y, page.data() + o, 4);
                    if (x != y && !excluded_at(excluded, a + o)) {
                        std::fprintf(stderr, "%s_VERIFY   %08x native=%08x original=%08x\n", name, a + o, x, y);
                        ++shown;
                    }
                }
            }
        }

        if (bad.empty() && differing.empty() && !only) {
            ++vs.clean;
        }

        if ((vs.runs & 0xffu) == 0 || !bad.empty() || !differing.empty()) {
            std::fprintf(stderr,
                         "%s_VERIFY runs=%lu identical=%lu page_mismatch=%lu register_mismatch=%lu "
                         "failed=%lu declined=%lu pages_compared=%zu\n",
                         name, vs.runs, vs.clean, vs.page_mismatch, vs.register_mismatch, vs.failed, vs.declined,
                         pages.size());
            if (fn.paths) {
                std::fprintf(stderr, "%s_PATHS calls=%lu ", name, fn.calls);
                fn.paths(stderr);
                std::fputc('\n', stderr);
            }
        }
    }

    close(down[1]);
    close(up[0]);
    int status;
    if (waitpid(child, &status, WNOHANG) == 0) {
        for (int t = 0; t < 100 && waitpid(child, &status, WNOHANG) == 0; ++t) {
            usleep(10000);
        }

        kill(child, SIGKILL);
        waitpid(child, &status, 0);
    }

    return completed;
}
} // namespace

bool run_native(Control& control, int id, NativeWalk walk) {
    Native& n = native_of(id);
    control.cpu.eip = n.entry;
    if (n.mode == Mode::off || !walk) {
        return control.run_call();
    }

    if (n.mode == Mode::verify && n.calls++ % n.every == 0) {
        return verify(control, n, walk);
    }

    return plain(control, n, walk);
}
} // namespace sacred

extern "C" int sacred_native_call(X86* c, int id, int (*walk)(X86*)) {
    if (sacred::native_of(id).mode == sacred::Mode::off) {
        return 0;
    }

    sacred::run_native(sacred::Control::of(c), id, walk);
    return 1;
}

extern "C" int sacred_native_mode(int id) {
    const sacred::Native& n = sacred::native_of(id);
    return n.mode == sacred::Mode::off ? 0 : n.mode == sacred::Mode::on ? 1 : 2;
}

extern "C" int sacred_tile_row_call(X86* c, int (*walk)(X86*)) {
    return sacred_native_call(c, sacred::native_tile_row, walk);
}

extern "C" void sacred_native_paths(int id, void (*print)(FILE* out)) {
    if (id >= 0 && id < sacred::native_count) {
        sacred::g_native[id].paths = print;
    }
}
