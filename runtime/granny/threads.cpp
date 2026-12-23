// The animation update of granny.dll on several host threads.
//
// GrannyAdvanceTime -> FUN_10007080(scene, dt) adds dt to the scene clock and runs two loops:
//   FUN_10007420  every animation control of the scene list ([scene+0x20]): active at the old clock t0?
//                 (FUN_100013a0) -> advance it to the new clock t1 (FUN_100016e0, which samples the animation and
//                 blends it into the bone records of the control's model through its vtable); then, when it is no
//                 longer active at t1 and frees itself ([control+0x10]), unlink and destroy it.
//   FUN_10007500  every model of the scene list ([scene+0x10]): FUN_10008460 computes the world matrix of each bone
//                 (FUN_10021690), after the model it is attached to ([model+0x74]) when that one is still stale this
//                 frame ([model+0x78] against the frame counter 0x1006dc54); then the frame counter goes up.
// Here each loop is a stand-in that splits its iterations into groups and runs the groups on helper threads and on
// the game thread at once. Every iteration still runs the generated code (or the existing stand-ins) of the original
// functions; only the order of iterations of different groups changes. Within a group the order is the list order.
//
// Why the result is the original's: no guest memory that an iteration of one group writes is read or written by an
// iteration of another group, with one exception below that commutes as well. Then every interleaving of the
// groups gives each iteration the inputs it has in the list order and leaves the same memory. What an iteration
// writes outside its stack:
//   control   its own fields ([+0x30], FUN_100016e0; the sampler state from [+0x6c], FUN_1001aa90), the bone records
//             of its model ([control+0x68]): the root bone [model+0xc] through FUN_10007da0 and every other track's
//             bone through the control's track map [[control+0x78] + 4i] (FUN_1001b270, FUN_10019020), and the
//             16-bit counters [binding+8] and [binding+0xa] of its binding ([control+0x60]), which FUN_1001aa90
//             increments when it copies the handle and decrements when it releases the copy (FUN_100043b0,
//             FUN_10005370; the release frees the binding when [+8] reaches zero).
//   model     the world matrices of its bones ([bone+0xec], FUN_10021690) and its stamp [model+0x78]; first those of
//             the model it is attached to ([model+0x74]) when that one is still stale this frame. It reads the world
//             matrix of every bone's parent ([bone+0xa8]), which may be a bone of another model.
// So the groups are:
//   controls  joined by model (and by the models their track maps reach). Controls of different models may share a
//             binding: its counters are the exception.
//             The generator makes those four INC/DEC atomic (tools/lift/generate.py ATOMIC_RMW16), and the only other
//             access in the loop is FUN_10005370's test of [+8] for zero after its decrement. Each sampling
//             decrements only after its own increment, so in every interleaving every value is at least the value
//             at the start; with that at least 1 the freeing path (FUN_10005000: the binding cache, operator delete)
//             never runs, as in the list order, and the counters end where they started, as in the list order.
//             Checked before every parallel run (else the original loop runs): every binding's [+8] is at least 1
//             and neither counter can wrap; only animation controls (vtable 0x1005cb70), pose controls (vtable
//             0x1005ca60: FUN_10019e20 copies or blends the entries of a pose, [control+0x60], read only, into the
//             bones of its track map [control+0x80] of the model [control+0x70]; no counters) and timer controls
//             (vtable 0x1005c9bc, whose advance writes only FUN_100016e0's fields) take part. A track map entry may
//             point into another model (of the scene list or of a control): that model joins the control's group;
//             an entry that points into no such model joins the controls that write the same record or one that
//             overlaps it; an entry whose record overlaps a known bone array otherwise sends the frame to the
//             original loop.
//             A control inactive at t0 is only tested: its model, binding and track map are neither read nor
//             written, so it forms a group of its own and the plan does not look at them either (they may point into
//             freed memory).
//             Destroying a control (the loop's tail) frees memory and unlinks list nodes; it is never done in
//             parallel: every control that frees itself must stay active at t1 (by the fields FUN_100013a0 reads:
//             [+8], [+0x18], [+0x20], [+0x28] and the class's length field), else the frame runs the original loop.
//             The advance does not write those fields; checked again after every parallel run, and the last
//             control's tail runs on the game thread (GRANNY_THREADS_FAULT and an abort otherwise).
//   models    joined by attachment ([model+0x74], recursively) and by every bone whose parent bone lies in the bone
//             array of another model that this loop updates. A parent bone in no updated model is only read.
// Shared by all and only read in the loops: the animation data, the scene clock, the frame counter and the
// "updating" flag 0x1006dc58 (both written by this stand-in before and after the parallel part, as the original
// writes them before and after the loop).
// Per-thread state: the guest registers, x87 state, stack and TEB of each helper (its own guest thread slot, see
// Pool::start). The host side: each helper is a Control of its own; it may only call the host functions that touch
// nothing shared (Control::helper, worker_host_allowed in control.cpp: _CIfmod, _CIacos, _CIpow, _ftol; anything
// else is a GuestFault), never grows its stack and never yields; the game thread keeps the baton and does not yield
// either (Control::no_yield) while helpers run, so no other guest thread runs in between. The code all this is about
// is pinned (pinned_code): with other bytes nothing is installed.
//
// What is not the original's, as in the stand-in contract of runtime/granny/native.c: EFLAGS, the dead stack below
// the loop's frame (iterations run on other stacks), the freed x87 registers and the x87 instruction pointers. EAX,
// ECX, EDX, the callee-saved registers, ESP, EIP, the x87 control word, tag word, top and condition codes and the
// sticky exception bits (ORed over all threads) are.
//
// Models whose bones nobody reads are left out of both loops and made up for on demand (poses.cpp).
//
// SACRED_GRANNY_THREADS=verify:N[:P] checks that in the running game: every Pth (default 64th) call of each loop
// forks the process before the loop; the child runs the original loop, the parent the threaded one, and both hash
// every committed guest page outside the stacks below the loop's frame and the helpers' stacks and TEBs. Differing
// pages are printed word by word (GRANNY_THREADS_VERIFY lines on stderr), and so are differing registers.
#include "threads.h"
#include "guest.h"
#include "native.h"
#include "poses.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#ifdef __APPLE__
#include <pthread/qos.h>
#endif

namespace sacred {
using namespace granny;
namespace {
constexpr uint32_t control_loop = 0x10007420u, model_loop = 0x10007500u;
constexpr uint32_t control_active = 0x100013a0u, control_advance = 0x100016e0u, model_update = 0x10008460u;
constexpr uint32_t control_auto_free = 0x100013f0u;
constexpr uint32_t vtable_animation = 0x1005cb70u, vtable_timer = 0x1005c9bcu, vtable_pose = 0x1005ca60u;
constexpr uint32_t updating_flag = 0x1006dc58u;
// Return addresses of the calls in the original loops.
constexpr uint32_t after_active_t0 = 0x10007458u, after_advance = 0x10007477u, after_active_t1 = 0x10007486u,
                   after_auto_free = 0x10007491u, after_model = 0x10007545u;
constexpr uint32_t edx_untouched = 0xed0c0de5u;
// The code the argument above is about: (address, length) pairs, FNV-1a over them in this order.
constexpr uint32_t pinned_code[][2] = {
    {0x10007080u, 0x39},  {0x10007420u, 0xda}, {0x10007500u, 0x6f},  {0x100013a0u, 0x38}, {0x100013f0u, 4},
    {0x100016e0u, 0x148}, {0x10008460u, 0x70}, {0x1001aa90u, 0x14f}, {0x100043b0u, 0x26}, {0x10005370u, 0x31},
    {0x10007da0u, 0x16},  {0x10021690u, 0x35}, {0x1001aa80u, 6},     {0x100197e0u, 4},    {0x1005cb70u, 12},
    {0x1005c9bcu, 12},    {0x10019e20u, 0xe1}, {0x10019e10u, 4},     {0x100198d0u, 4},    {0x10019940u, 0xd},
    {0x100198c0u, 4},     {0x10019010u, 0xf},  {0x10019020u, 0xd},   {0x1005ca60u, 12},   {0x1001b270u, 0xfc},
};
constexpr uint32_t pinned_hash = 0x6d9d4d2cu;

enum class Mode { off, on, verify };
Mode g_mode = Mode::off;
unsigned g_threads = 0;
unsigned g_verify_every = 64; // a power of two
GrannyRegion g_original_controls = nullptr, g_original_models = nullptr;
bool g_bypass = false; // the forked child runs the original loops

struct Group {
    std::vector<uint32_t> items; // controls or models, in list order
    std::vector<uint32_t> index; // their positions in the list
    // controls: the pose of each item's model; models: those of all models of the group, and whether they all rest.
    std::vector<Pose*> poses;
    bool rest = false;
    bool outside = false; // a control of the group writes other bones than poses.cpp can leave out
    uint64_t cost = 0;
    // Results of the group's run.
    uint32_t edx = 0;
    int64_t edx_at = -1; // list position of the last item that left EDX changed
    uint16_t sticky = 0;
};

struct Phase {
    bool models = false;
    uint32_t scene = 0, t0lo = 0, t0hi = 0, t1lo = 0, t1hi = 0;
    uint32_t main_esp = 0;  // ESP of the original loop's frame on the game thread
    uint32_t local_ptr = 0; // the model loop's local whose address it passes on
    std::vector<Group> groups;
    std::vector<size_t> order; // by cost, largest first
    // Poses (poses.cpp) that must be made up for before the groups run: these, or all.
    std::vector<Pose*> settle;
    bool settle_all = false;
    X86 base{}; // x87 control word and friends for the helpers
};

void run_group(Control& k, uint32_t esp, Phase& p, Group& g) {
    if (p.models && !g.rest) {
        // A model of the group may have rested while its controls were advanced.
        for (Pose* pose : g.poses) {
            settle_sample(k, *pose);
            pose->world = false; // computed now
        }
    }

    for (size_t i = 0; i < g.items.size(); ++i) {
        const uint32_t item = g.items[i];
        if (!p.models) {
            k.cpu.r[R_EAX] = p.t0hi;
            if (call(k, esp, control_active, after_active_t0, item, {p.t0lo, p.t0hi}) & 0xff) {
                k.cpu.r[R_EAX] = p.t1lo;
                k.cpu.r[R_EDX] = p.t0lo;
                const Advancing advancing(g.poses[i], !g.outside && resting(g.poses[i]));
                call(k, esp, control_advance, after_advance, item, {p.t0lo, p.t0hi, p.t1lo, p.t1hi});
                g.edx = k.cpu.r[R_EDX];
                g.edx_at = g.index[i];
            }
        } else if (g.rest) {
            if (rest_world(k, esp, *pose_of(item))) {
                g.edx = rd32(k.memory, item + 0x18) + rd32(k.memory, item + 0x10) * bone_stride;
                g.edx_at = g.index[i];
            }
        } else {
            k.cpu.r[R_EAX] = p.local_ptr;
            k.cpu.r[R_EDX] = edx_untouched;
            call(k, esp, model_update, after_model, item, {p.scene, p.local_ptr});
            if (k.cpu.r[R_EDX] != edx_untouched) {
                g.edx = k.cpu.r[R_EDX];
                g.edx_at = g.index[i];
            }
        }
    }

    g.sticky = uint16_t(k.cpu.fpu_sw & 0x3fu);
}

// ------------------------------------------------------------------------------------------------ helper threads
struct Helper {
    std::unique_ptr<Thread> guest;
    std::thread host;
    uint32_t esp = 0;
};

class Pool {
public:
    void start(Control& main, unsigned helpers) {
        for (unsigned i = 0; i < helpers; ++i) {
            auto* h = new Helper; // lives as long as the process
            // Guest thread slots counted down from the last one, far from the ids the game's own threads get.
            h->guest = std::make_unique<Thread>(main.memory, 31 - i, std::vector<TlsTemplate>{});
            // Commit 448 KiB of the 1 MiB slot now: a helper never grows its stack (Control::helper).
            if (!h->guest->grow_to(h->guest->stack_top - 0x70000u)) {
                throw GuestFault("granny threads: helper stack");
            }

            h->esp = h->guest->stack_top - 0x40;
            helpers_.push_back(h);
        }

        ready_ = 0;
        for (Helper* h : helpers_) {
            h->host = std::thread([this, h, &main] { loop(main, h); });
            h->host.detach();
        }

        while (ready_.load() != helpers) {
            std::this_thread::yield();
        }

        if (!error_.empty()) {
            throw GuestFault(error_);
        }
    }

    void run(Control& main, Phase& p) {
        p.base = main.cpu;
        next_ = 0;
        phase_ = &p;
        const uint64_t epoch = epoch_.load() + 1;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            epoch_ = epoch;
            open_ = epoch;
        }

        cv_.notify_all();
        work(main, p.main_esp, p);
        open_ = 0;
        while (active_.load() != 0) {
            pause();
        }

        if (!error_.empty()) {
            const std::string e = error_;
            error_.clear();
            throw GuestFault(e);
        }
    }

    const std::vector<Helper*>& helpers() const { return helpers_; }

private:
    static void pause() {
#if defined(__aarch64__)
        __asm__ __volatile__("yield");
#elif defined(__x86_64__)
        __builtin_ia32_pause();
#endif
    }

    void work(Control& k, uint32_t esp, Phase& p) {
        try {
            for (;;) {
                const size_t i = next_.fetch_add(1);
                if (i >= p.order.size()) {
                    break;
                }

                run_group(k, esp, p, p.groups[p.order[i]]);
            }
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (error_.empty()) {
                error_ = std::string("granny threads: ") + e.what();
            }

            next_ = p.order.size();
        }
    }

    void loop(Control& main, Helper* h) {
#ifdef __APPLE__
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
        std::unique_ptr<Control> k;
        try {
            k = std::make_unique<Control>(main, *h->guest);
            k->helper = true;
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lock(mutex_);
            error_ = e.what();
        }

        ready_.fetch_add(1);
        if (!k) {
            return;
        }

        uint64_t seen = 0;
        for (;;) {
            // Spin a little first: the model loop follows the control loop at once.
            const auto spin_until = std::chrono::steady_clock::now() + std::chrono::microseconds(300);
            while (epoch_.load() == seen && std::chrono::steady_clock::now() < spin_until) {
                for (int i = 0; i < 64; ++i) {
                    pause();
                }
            }

            if (epoch_.load() == seen) {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] { return epoch_.load() != seen; });
            }

            seen = epoch_.load();
            active_.fetch_add(1);
            if (open_.load() == seen) {
                Phase& p = *phase_;
                X86& c = k->cpu;
                std::memcpy(c.st, p.base.st, sizeof c.st);
                c.fpu_top = p.base.fpu_top;
                c.fpu_cw = p.base.fpu_cw;
                c.fpu_sw = p.base.fpu_sw;
                c.fpu_tag = p.base.fpu_tag;
                c.fpu_pending = p.base.fpu_pending;
                c.mxcsr = p.base.mxcsr;
                c.eflags_df = p.base.eflags_df;
                c.direct_depth = 0;
                work(*k, h->esp, p);
            }

            active_.fetch_sub(1);
        }
    }

    std::vector<Helper*> helpers_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<uint64_t> epoch_{0}, open_{0};
    std::atomic<unsigned> active_{0}, ready_{0};
    std::atomic<size_t> next_{0};
    Phase* phase_ = nullptr;
    std::string error_;
};

Pool* g_pool = nullptr;

// ------------------------------------------------------------------------------------------------ grouping
class Union {
public:
    uint32_t find(uint32_t key) {
        auto it = parent_.find(key);
        if (it == parent_.end()) {
            parent_.emplace(key, key);
            return key;
        }

        uint32_t root = key;
        while (parent_[root] != root) {
            root = parent_[root];
        }

        while (parent_[key] != root) {
            const uint32_t up = parent_[key];
            parent_[key] = root;
            key = up;
        }

        return root;
    }

    void join(uint32_t a, uint32_t b) {
        a = find(a), b = find(b);
        if (a != b) {
            parent_[a] = b;
        }
    }

    void clear() { parent_.clear(); }

private:
    std::unordered_map<uint32_t, uint32_t> parent_;
};

void form_groups(Phase& p, const std::vector<uint32_t>& items, const std::vector<uint32_t>& keys,
                 const std::vector<uint64_t>& costs, Union& u) {
    std::unordered_map<uint32_t, size_t> by_root;
    for (size_t i = 0; i < items.size(); ++i) {
        const uint32_t root = u.find(keys[i]);
        auto [it, fresh] = by_root.emplace(root, p.groups.size());
        if (fresh) {
            p.groups.emplace_back();
        }

        Group& g = p.groups[it->second];
        g.items.push_back(items[i]);
        g.index.push_back(uint32_t(i));
        g.cost += costs[i];
    }

    p.order.resize(p.groups.size());
    for (size_t i = 0; i < p.order.size(); ++i) {
        p.order[i] = i;
    }

    std::stable_sort(p.order.begin(), p.order.end(),
                     [&](size_t a, size_t b) { return p.groups[a].cost > p.groups[b].cost; });
}

// ------------------------------------------------------------------------------------------------ statistics
struct Stats {
    unsigned long calls = 0, parallel = 0, fallback[8] = {};
    double groups = 0, largest_share = 0;
    double plan_us = 0, run_us = 0; // wall time of the parallel calls outside verification: planning, the rest
};
Stats g_stats[2];
const char* const fallback_names[8] = {"few-groups",    "other-control-class", "may-expire", "binding-count",
                                       "list-too-long", "foreign-bone",        "",           ""};

void report(int which) {
    const Stats& s = g_stats[which];
    std::fprintf(stderr,
                 "GRANNY_THREADS %s calls=%lu parallel=%lu mean_groups=%.1f mean_largest_group=%.1f%% plan_us=%.1f "
                 "run_us=%.1f fallback:",
                 which ? "models" : "controls", s.calls, s.parallel, s.parallel ? s.groups / double(s.parallel) : 0.0,
                 s.parallel ? 100.0 * s.largest_share / double(s.parallel) : 0.0,
                 s.parallel ? s.plan_us / double(s.parallel) : 0.0, s.parallel ? s.run_us / double(s.parallel) : 0.0);
    for (unsigned i = 0; i < 8; ++i) {
        if (s.fallback[i]) {
            std::fprintf(stderr, " %s=%lu", fallback_names[i], s.fallback[i]);
        }
    }

    std::fprintf(stderr, "\n");
}

void count(int which, const Phase* p, int fallback) {
    Stats& s = g_stats[which];
    ++s.calls;
    if (fallback >= 0) {
        ++s.fallback[fallback];
    } else {
        ++s.parallel;
        s.groups += double(p->groups.size());
        uint64_t total = 0;
        for (const Group& g : p->groups) {
            total += g.cost;
        }

        if (total) {
            s.largest_share += double(p->groups[p->order[0]].cost) / double(total);
        }
    }

    if ((s.calls & 0x3ffu) == 0) {
        report(which);
        if (which) {
            report_poses();
        }
    }
}

// ------------------------------------------------------------------------------------------------ the control loop
// The field the class's vtable +4 returns: FUN_1001aa80, FUN_100197e0, FUN_10019e10.
uint32_t length_field(uint32_t vtable) {
    return vtable == vtable_animation ? 0x80u : vtable == vtable_pose ? 0x68u : 0x60u;
}

// Whether FUN_100013a0 holds for `control` at t: [+8] set and [+0x28] * (length / [+0x20]) + [+0x18] > t, the
// length being the class's field read by vtable +4. 0: inactive, 1: active, -1: too close to tell from C doubles.
int predicted_active(Memory& m, uint32_t control, uint32_t vtable, double t) {
    if (!rd8(m, control + 8)) {
        return 0;
    }

    const double length = rdf64(m, control + length_field(vtable));
    const double v = rdf64(m, control + 0x28) * (length / rdf64(m, control + 0x20)) + rdf64(m, control + 0x18);
    const double margin = 1e-9 * (1.0 + (t < 0 ? -t : t));
    if (v > t + margin) {
        return 1;
    }

    return v <= t - margin ? 0 : -1;
}

struct ActiveFields {
    uint8_t flag;
    double a, b, c, length;
    bool operator==(const ActiveFields& o) const {
        return flag == o.flag && !std::memcmp(&a, &o.a, 8) && !std::memcmp(&b, &o.b, 8) && !std::memcmp(&c, &o.c, 8) &&
               !std::memcmp(&length, &o.length, 8);
    }
};

ActiveFields active_fields(Memory& m, uint32_t control, uint32_t vtable) {
    return {rd8(m, control + 8), rdf64(m, control + 0x18), rdf64(m, control + 0x20), rdf64(m, control + 0x28),
            rdf64(m, control + length_field(vtable))};
}

// The bone arrays of the scene's models ([scene+0x10]) and of the controls' models, sorted, to find the model a bone
// pointer belongs to.
struct BoneRange {
    uint32_t begin, end, model;
};

uint32_t model_of_bone(const std::vector<BoneRange>& ranges, uint32_t bone) {
    auto it = std::upper_bound(ranges.begin(), ranges.end(), bone,
                               [](uint32_t v, const BoneRange& r) { return v < r.begin; });
    if (it == ranges.begin() || bone >= (it - 1)->end || (bone - (it - 1)->begin) % bone_stride) {
        return 0;
    }

    return (it - 1)->model;
}

// The bones a control writes through its track map: entries [map + 4i] for first <= i < n (FUN_10019020). A bone of
// another known model joins that model to the control's group; a bone of no known model joins the
// group of the other controls that write that record or one it overlaps (`loose`, joined in plan_controls); a record
// that overlaps a scene model's bone array without being one of
// its bones sends the frame to the original loop. `outside`: one of them is not a bone of `model`, or its root bone.
bool track_map_models(Memory& m, const std::vector<BoneRange>& ranges, Union& u, std::vector<uint32_t>& loose,
                      uint32_t control, uint32_t model, uint32_t map, uint32_t first, uint32_t n, bool& outside) {
    if (n > 4096) {
        return false;
    }

    const uint32_t bones = rd32(m, model + 0x18), end = bones + rd32(m, model + 0x10) * bone_stride;
    const uint32_t root = bones + rd32(m, model + 0xc) * bone_stride;
    for (uint32_t i = first; i < n; ++i) {
        const uint32_t bone = rd32(m, map + 4 * i);
        if (bone == root) {
            outside = true;
        }

        if (!bone || (bone >= bones && bone < end && (bone - bones) % bone_stride == 0)) {
            continue;
        }

        outside = true;
        uint32_t other = model_of_bone(ranges, bone);
        if (!other) {
            // A bone of no model of this scene: no control of the scene reaches it through its own model, so the
            // controls that write such bones only have to stay together (one key for all of them), unless the
            // record overlaps a scene model's bone array.
            auto it = std::lower_bound(ranges.begin(), ranges.end(), bone,
                                       [](const BoneRange& r, uint32_t v) { return r.end <= v; });
            if (it != ranges.end() && it->begin < bone + bone_stride) {
                static int shown;
                if (shown++ < 8) {
                    std::fprintf(stderr,
                                 "GRANNY_THREADS_DIAG control %08x model %08x track %u/%u bone %08x overlaps model "
                                 "%08x\n",
                                 control, model, i, n, bone, it->model);
                }

                return false;
            }

            loose.push_back(bone); // its own key; records closer than a bone apart are joined afterwards
            other = bone;
        }

        u.join(model, other);
    }

    return true;
}

// Prepares the parallel run of the control loop; the reason for the original loop otherwise.
int plan_controls(Control& k, Phase& p, std::vector<uint32_t>& controls, std::vector<ActiveFields>& watched) {
    Memory& m = k.memory;
    const uint32_t esp = k.cpu.r[R_ESP];
    p.scene = k.cpu.r[R_ECX];
    p.t0lo = rd32(m, esp + 4), p.t0hi = rd32(m, esp + 8);
    p.t1lo = rd32(m, p.scene + 8), p.t1hi = rd32(m, p.scene + 12);
    double t0, t1;
    const uint64_t t0bits = uint64_t(p.t0lo) | uint64_t(p.t0hi) << 32;
    const uint64_t t1bits = uint64_t(p.t1lo) | uint64_t(p.t1hi) << 32;
    std::memcpy(&t0, &t0bits, 8);
    std::memcpy(&t1, &t1bits, 8);
    // The original's frame: PUSH EBP, AND ESP,-8, SUB ESP,0xc, PUSH EBX/ESI/EDI.
    p.main_esp = ((esp - 4) & ~7u) - 0xc - 0xc;
    const uint32_t head = p.scene + 0x20;
    std::vector<uint32_t> keys;
    std::vector<uint64_t> costs;
    std::vector<Pose*> poses;
    std::vector<uint32_t> outside; // controls that write bones outside their model or its root, and pose controls
    static Union u;
    u.clear();
    std::unordered_map<uint32_t, unsigned> binding_uses;
    static std::vector<BoneRange> ranges;
    static std::vector<uint32_t> loose; // track map bones of no known model
    ranges.clear();
    loose.clear();
    for (uint32_t node = rd32(m, p.scene + 0x10), n = 0; node != p.scene + 0x10 && n < 100000;
         node = rd32(m, node), ++n) {
        const uint32_t model = rd32(m, node + 8) & ~3u, count = rd32(m, model + 0x10);
        if (count && count < 4096) {
            const uint32_t bones = rd32(m, model + 0x18);
            ranges.push_back({bones, bones + count * bone_stride, model});
        }
    }

    // And the models of the controls, which the scene need not list (not of those inactive at t0, see below).
    for (uint32_t node = rd32(m, head), n = 0; node != head && n < 100000; node = rd32(m, node), ++n) {
        const uint32_t control = rd32(m, node + 8) & ~3u, vtable = rd32(m, control);
        const bool owns_model =
            (vtable == vtable_animation || vtable == vtable_pose) && predicted_active(m, control, vtable, t0) != 0;
        const uint32_t model = !owns_model                  ? 0
                               : vtable == vtable_animation ? rd32(m, control + 0x68)
                                                            : rd32(m, control + 0x70);
        const uint32_t count = model ? rd32(m, model + 0x10) : 0;
        if (count && count < 4096) {
            const uint32_t bones = rd32(m, model + 0x18);
            ranges.push_back({bones, bones + count * bone_stride, model});
        }
    }

    std::sort(ranges.begin(), ranges.end(), [](const BoneRange& a, const BoneRange& b) { return a.begin < b.begin; });
    ranges.erase(
        std::unique(ranges.begin(), ranges.end(),
                    [](const BoneRange& a, const BoneRange& b) { return a.begin == b.begin && a.model == b.model; }),
        ranges.end());
    for (size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i].begin < ranges[i - 1].end) {
            return 5; // bone arrays that overlap: nothing to go by
        }
    }

    for (uint32_t node = rd32(m, head); node != head; node = rd32(m, node)) {
        if (controls.size() > 100000) {
            return 4;
        }

        const uint32_t control = rd32(m, node + 8) & ~3u;
        const uint32_t vtable = rd32(m, control);
        if (vtable != vtable_animation && vtable != vtable_timer && vtable != vtable_pose) {
            return 1;
        }

        if (rd8(m, control + 0x10)) {
            if (predicted_active(m, control, vtable, t1) != 1) {
                return 2;
            }

            watched.push_back(active_fields(m, control, vtable));
        }

        controls.push_back(control);
        keys.push_back(control);
        poses.push_back(nullptr);
        if (predicted_active(m, control, vtable, t0) == 0) {
            // The loop only tests it (FUN_100013a0 reads its own fields): its model, binding and track map are not
            // touched, and may be stale (a disabled control whose model was freed and its memory reused).
            costs.push_back(1);
        } else if (vtable == vtable_animation) {
            // FUN_1001aa90: the root bone [model+0xc] of the model's own array (FUN_10007da0), then tracks 1.. of the
            // binding's track list ([[binding+4] & ~3], count at +0x1c) through the map [control+0x78]
            // (FUN_1001b270).
            const uint32_t model = rd32(m, control + 0x68), binding = rd32(m, control + 0x60);
            bool leaves_model = false;
            u.join(control, model);
            poses.back() = pose_of(model);
            if (rd8(m, model + 0x6c)) {
                const uint32_t tracks = rd32(m, binding + 4) & ~3u;
                const TrackMap map{rd32(m, control + 0x78), rd32(m, tracks + 0x1c), rd32(m, model + 0x18)};
                if (!stays_in_model(control, map)) {
                    if (rd32(m, model + 0xc) >= rd32(m, model + 0x10) ||
                        !track_map_models(m, ranges, u, loose, control, model, map.bones, 1, map.count, leaves_model)) {
                        return 5;
                    }

                    if (!leaves_model) {
                        note_stays_in_model(control, map);
                    }
                }
            }

            if (leaves_model) {
                outside.push_back(control);
            }

            ++binding_uses[binding];
            costs.push_back(rd8(m, model + 0x6c) ? 1 + rd32(m, model + 0x10) : 1);
        } else if (vtable == vtable_pose) {
            // FUN_10019e20: entries 0.. of the pose [control+0x60] (count at +0x10, read only) into the bones of the
            // map [control+0x80] (FUN_10019020 on [control+0x74]) of the model [control+0x70].
            const uint32_t model = rd32(m, control + 0x70);
            bool leaves_model = false;
            u.join(control, model);
            outside.push_back(control);
            if (rd8(m, model + 0x6c) && !track_map_models(m, ranges, u, loose, control, model, rd32(m, control + 0x80),
                                                          0, rd32(m, rd32(m, control + 0x60) + 0x10), leaves_model)) {
                return 5;
            }

            costs.push_back(rd8(m, model + 0x6c) ? 1 + rd32(m, model + 0x10) : 1);
        } else {
            costs.push_back(1);
        }
    }

    for (const auto& [binding, uses] : binding_uses) {
        const uint32_t a = rd16(m, binding + 8), b = rd16(m, binding + 10);
        // [+8] is the count FUN_10005370 tests for zero; [+0xa] (0 while no sampling is under way) only must not
        // wrap. Every control may have its sampling under way at once.
        if (a < 1 || a + uses > 0xffffu || b + uses > 0xffffu) {
            return 3;
        }
    }

    std::sort(loose.begin(), loose.end());
    for (size_t i = 1; i < loose.size(); ++i) {
        if (loose[i] - loose[i - 1] < bone_stride) {
            u.join(loose[i], loose[i - 1]);
        }
    }

    form_groups(p, controls, keys, costs, u);
    for (Group& g : p.groups) {
        for (uint32_t i : g.index) {
            g.poses.push_back(poses[i]);
        }
    }

    if (poses_installed() && !outside.empty()) {
        std::unordered_set<uint32_t> roots;
        for (uint32_t control : outside) {
            roots.insert(u.find(control));
        }

        for (Group& g : p.groups) {
            g.outside = roots.count(u.find(g.items[0])) != 0;
        }

        for (const BoneRange& r : ranges) {
            Pose* pose = roots.count(u.find(r.model)) ? pose_of(r.model) : nullptr;
            if (pose) {
                p.settle.push_back(pose);
            }
        }

        p.settle_all = !loose.empty();
    }

    return p.groups.size() < 2 ? 0 : -1;
}

void parallel_controls(Control& k, Phase& p, const std::vector<uint32_t>& controls,
                       const std::vector<ActiveFields>& watched) {
    const X86 entry = k.cpu;
    const uint32_t esp = entry.r[R_ESP];
    k.no_yield = true;
    try {
        g_pool->run(k, p);
    } catch (...) {
        k.no_yield = false;
        throw;
    }

    k.no_yield = false;
    // The precondition of the order change, again on the state after the run.
    Memory& m = k.memory;
    size_t w = 0;
    for (uint32_t control : controls) {
        if (rd8(m, control + 0x10)) {
            const uint32_t vtable = rd32(m, control);
            if (!(active_fields(m, control, vtable) == watched[w++])) {
                std::fprintf(stderr, "GRANNY_THREADS_FAULT control %08x changed a field of its activity check\n",
                             control);
                std::abort();
            }
        }
    }

    // The tail of the last iteration on the game thread: x87 condition codes as the original leaves them.
    uint16_t sticky = 0;
    const Group* last = nullptr;
    for (const Group& g : p.groups) {
        sticky |= g.sticky;
        if (g.edx_at >= 0 && (!last || g.edx_at > last->edx_at)) {
            last = &g;
        }
    }

    const uint32_t control = controls.back();
    k.cpu.r[R_EAX] = p.t1hi;
    if (!(call(k, p.main_esp, control_active, after_active_t1, control, {p.t1lo, p.t1hi}) & 0xff)) {
        if (call(k, p.main_esp, control_auto_free, after_auto_free, control, {}) & 0xff) {
            std::fprintf(stderr, "GRANNY_THREADS_FAULT control %08x expired against the prediction\n", control);
            std::abort();
        }
    }

    for (int r : {R_EBX, R_EBP, R_ESI, R_EDI}) {
        k.cpu.r[r] = entry.r[r];
    }

    k.cpu.r[R_EAX] = p.scene + 0x20;
    k.cpu.r[R_ECX] = p.scene;
    k.cpu.r[R_EDX] = last ? last->edx : entry.r[R_EDX];
    k.cpu.fpu_sw |= sticky;
    k.cpu.eip = rd32(m, esp);
    k.cpu.r[R_ESP] = esp + 4 + 8;
}

// ------------------------------------------------------------------------------------------------ the model loop
int plan_models(Control& k, Phase& p, std::vector<uint32_t>& models) {
    Memory& m = k.memory;
    const uint32_t esp = k.cpu.r[R_ESP];
    p.models = true;
    p.scene = k.cpu.r[R_ECX];
    p.main_esp = esp - 0x1c; // PUSH -1, handler, FS:[0], ECX, EBP, ESI, EDI
    p.local_ptr = esp - 0x10;
    const uint32_t head = p.scene + 0x10;
    for (uint32_t node = rd32(m, head); node != head; node = rd32(m, node)) {
        if (models.size() > 100000) {
            return 4;
        }

        models.push_back(rd32(m, node + 8) & ~3u);
    }

    // Every model the loop may update: the listed ones and those they are attached to.
    static Union u;
    u.clear();
    struct Range {
        uint32_t begin, end, model;
    };
    std::vector<Range> ranges;
    std::vector<uint32_t> updated;
    {
        std::unordered_map<uint32_t, bool> seen;
        for (uint32_t model : models) {
            for (uint32_t at = model, depth = 0; at && depth < 64; at = rd32(m, at + 0x74), ++depth) {
                if (!seen.emplace(at, true).second) {
                    break;
                }

                updated.push_back(at);
                const uint32_t parent = rd32(m, at + 0x74);
                if (parent) {
                    u.join(at, parent);
                }
            }
        }
    }

    for (uint32_t model : updated) {
        if (rd8(m, model + 0x6c)) {
            const uint32_t bones = rd32(m, model + 0x18), count = rd32(m, model + 0x10);
            if (count) {
                ranges.push_back({bones, bones + count * bone_stride, model});
            }
        }
    }

    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.begin < b.begin; });
    std::vector<uint32_t> linked; // models with a bone under one of another model they are not attached to
    for (const Range& r : ranges) {
        Pose* const pose = pose_of(r.model);
        if (pose && parents_in_model(*pose)) {
            continue;
        }

        bool inside = true;
        for (uint32_t bone = r.begin; bone < r.end; bone += bone_stride) {
            const uint32_t parent = rd32(m, bone + 0xa8);
            if (!parent || (parent >= r.begin && parent < r.end)) {
                continue;
            }

            inside = false;
            auto it = std::upper_bound(ranges.begin(), ranges.end(), parent,
                                       [](uint32_t v, const Range& x) { return v < x.begin; });
            if (it != ranges.begin() && parent < (it - 1)->end) {
                u.join(r.model, (it - 1)->model);
                if (rd32(m, r.model + 0x74) != (it - 1)->model) {
                    linked.push_back(r.model);
                }
            }
        }

        if (pose && inside) {
            note_parents_in_model(*pose);
        }
    }

    std::vector<uint64_t> costs;
    for (uint32_t model : models) {
        costs.push_back(rd8(m, model + 0x6c) ? 1 + rd32(m, model + 0x10) : 1);
    }

    form_groups(p, models, models, costs, u);
    if (poses_installed()) {
        std::unordered_map<uint32_t, Group*> by_root;
        for (Group& g : p.groups) {
            by_root.emplace(u.find(g.items[0]), &g);
            g.rest = true;
        }

        for (uint32_t model : updated) {
            Group& g = *by_root.at(u.find(model));
            Pose* pose = pose_of(model);
            g.rest = g.rest && resting(pose);
            if (pose) {
                g.poses.push_back(pose);
            }
        }

        for (uint32_t model : linked) {
            by_root.at(u.find(model))->rest = false;
        }
    }

    return p.groups.size() < 2 ? 0 : -1;
}

void parallel_models(Control& k, Phase& p) {
    const X86 entry = k.cpu;
    const uint32_t esp = entry.r[R_ESP];
    Memory& m = k.memory;
    uint8_t one = 1;
    m.write(updating_flag, &one, 1);
    k.no_yield = true;
    try {
        g_pool->run(k, p);
    } catch (...) {
        k.no_yield = false;
        throw;
    }

    k.no_yield = false;
    uint16_t sticky = 0;
    const Group* last = nullptr;
    for (const Group& g : p.groups) {
        sticky |= g.sticky;
        if (g.edx_at >= 0 && (!last || g.edx_at > last->edx_at)) {
            last = &g;
        }
    }

    const uint32_t counter = rd32(m, frame_counter) + 1;
    uint8_t zero = 0;
    m.write(updating_flag, &zero, 1);
    m.store32(frame_counter, counter);
    k.cpu = entry;
    // x87: what the last iteration left, i.e. the helpers' state is irrelevant except for the sticky bits.
    k.cpu.fpu_sw |= sticky;
    k.cpu.r[R_EAX] = counter;
    k.cpu.r[R_ECX] = rd32(m, entry.fs_base);
    k.cpu.r[R_EDX] = last ? last->edx : entry.r[R_EDX];
    k.cpu.eip = rd32(m, esp);
    k.cpu.r[R_ESP] = esp + 4;
}

// ------------------------------------------------------------------------------------------------ verification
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

struct Excluded {
    uint32_t begin, end;
};

bool excluded_at(const std::vector<Excluded>& excluded, uint32_t a) {
    for (const Excluded& e : excluded) {
        if (a >= e.begin && a < e.end) {
            return true;
        }
    }

    return false;
}

// Hashes of every committed readable guest page, the excluded bytes taken as zero.
std::vector<std::pair<uint32_t, uint64_t>> hash_pages(Memory& m, const std::vector<Excluded>& excluded) {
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
        for (const Excluded& e : excluded) {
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

struct VerifyStats {
    unsigned long runs = 0, clean = 0, page_mismatch = 0, register_mismatch = 0, failed = 0;
};
VerifyStats g_verify[2];

// Runs `threaded` (which must leave k.cpu as the loop leaves it) in this process and the original loop in a forked
// child, and compares guest memory and registers afterwards.
template <class Threaded> void verify(Control& k, int which, Threaded threaded) {
    VerifyStats& vs = g_verify[which];
    const X86 entry = k.cpu;
    const uint32_t esp = entry.r[R_ESP];
    std::vector<Excluded> excluded;
    excluded.push_back({rd32(k.memory, entry.fs_base + 8) & ~(Memory::page_size - 1), esp}); // dead stack
    for (Helper* h : g_pool->helpers()) {
        excluded.push_back({h->guest->stack_top - 0x100000u, h->guest->stack_top});
        excluded.push_back({h->guest->teb, h->guest->teb + Memory::page_size});
        excluded.push_back({h->guest->tls_vector, h->guest->tls_vector + 0x10000u});
    }

    int down[2], up[2];
    if (pipe(down) || pipe(up)) {
        threaded();
        return;
    }

    std::fflush(stderr);
    const pid_t child = fork();
    if (child == 0) {
        close(down[1]);
        close(up[0]);
        k.no_yield = true;
        g_bypass = true;
        int ok = 1;
        const uint32_t ret = rd32(k.memory, esp);
        try {
            if (!k.run_call()) {
                ok = 0;
            }

            k.memory.store32(esp, ret); // run_call leaves its sentinel in the slot; the CALL left this
        } catch (...) {
            ok = 0;
        }

        X86 result = k.cpu;
        auto pages = hash_pages(k.memory, excluded);
        const uint64_t n = pages.size();
        write_all(up[1], &ok, sizeof ok);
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
        threaded();
        return;
    }

    ++vs.runs;
    threaded();
    const X86 mine = k.cpu;
    auto pages = hash_pages(k.memory, excluded);
    int ok = 0;
    X86 theirs{};
    uint64_t n = 0;
    std::vector<std::pair<uint32_t, uint64_t>> other;
    bool got = read_all(up[0], &ok, sizeof ok, 30000) && read_all(up[0], &theirs, sizeof theirs, 30000) &&
               read_all(up[0], &n, sizeof n, 30000) && n < (1u << 24);
    if (got) {
        other.resize(n);
        got = read_all(up[0], other.data(), n * sizeof other[0], 30000);
    }

    const char* name = which ? "models" : "controls";
    if (!got || !ok) {
        ++vs.failed;
        std::fprintf(stderr, "GRANNY_THREADS_VERIFY %s run=%lu the child failed (%s)\n", name, vs.runs,
                     got ? "the original loop left by a transfer" : "no answer");
    } else {
        // Registers.
        std::string bad;
        static const char* const names[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
        char line[96];
        for (int r = 0; r < 8; ++r) {
            if (mine.r[r] != theirs.r[r]) {
                std::snprintf(line, sizeof line, " %s=%08x/%08x", names[r], mine.r[r], theirs.r[r]);
                bad += line;
            }
        }

        if (mine.eip != theirs.eip) {
            std::snprintf(line, sizeof line, " eip=%08x/%08x", mine.eip, theirs.eip);
            bad += line;
        }

        if (mine.fpu_cw != theirs.fpu_cw || mine.fpu_tag != theirs.fpu_tag || mine.fpu_top != theirs.fpu_top ||
            (mine.fpu_sw & 0x473fu) != (theirs.fpu_sw & 0x473fu) || mine.fpu_pending != theirs.fpu_pending) {
            std::snprintf(line, sizeof line, " x87 cw=%04x/%04x sw=%04x/%04x tag=%04x/%04x top=%u/%u", mine.fpu_cw,
                          theirs.fpu_cw, mine.fpu_sw, theirs.fpu_sw, mine.fpu_tag, theirs.fpu_tag, mine.fpu_top,
                          theirs.fpu_top);
            bad += line;
        }

        // Pages.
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
            std::fprintf(stderr, "GRANNY_THREADS_VERIFY %s run=%lu registers threaded/original:%s\n", name, vs.runs,
                         bad.c_str());
        }

        if (!differing.empty() || only) {
            ++vs.page_mismatch;
            std::fprintf(stderr, "GRANNY_THREADS_VERIFY %s run=%lu pages=%zu differing=%zu committed_in_one_only=%u\n",
                         name, vs.runs, pages.size(), differing.size(), only);
            std::vector<uint8_t> page(Memory::page_size);
            unsigned shown = 0;
            for (size_t d = 0; d < differing.size() && d < 8; ++d) {
                const uint32_t a = differing[d];
                std::fprintf(stderr, "GRANNY_THREADS_VERIFY %s  page %08x\n", name, a);
                if (!write_all(down[1], &a, 4) || !read_all(up[0], page.data(), page.size(), 30000)) {
                    break;
                }

                const uint8_t* here = reinterpret_cast<const uint8_t*>(k.memory.host_address(a));
                for (uint32_t o = 0; o < Memory::page_size && shown < 32; o += 4) {
                    uint32_t x, y;
                    std::memcpy(&x, here + o, 4);
                    std::memcpy(&y, page.data() + o, 4);
                    if (x != y && !excluded_at(excluded, a + o)) {
                        std::fprintf(stderr, "GRANNY_THREADS_VERIFY %s   %08x threaded=%08x original=%08x\n", name,
                                     a + o, x, y);
                        ++shown;
                    }
                }
            }
        }

        if (bad.empty() && differing.empty() && !only) {
            ++vs.clean;
        }

        if ((vs.runs & 0xfu) == 0 || !bad.empty() || !differing.empty()) {
            std::fprintf(stderr,
                         "GRANNY_THREADS_VERIFY %s runs=%lu identical=%lu page_mismatch=%lu register_mismatch=%lu "
                         "failed=%lu pages_compared=%zu\n",
                         name, vs.runs, vs.clean, vs.page_mismatch, vs.register_mismatch, vs.failed, pages.size());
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
}

// ------------------------------------------------------------------------------------------------ the stand-ins
unsigned long g_calls[2];

// The original loop to its return (the reference timing: its region code alone may hand back to the driver early).
void run_original(Control& k) {
    const uint32_t esp = k.cpu.r[R_ESP], ret = rd32(k.memory, esp);
    g_bypass = true;
    const bool done = k.run_call();
    g_bypass = false;
    if (done) {
        k.memory.store32(esp, ret);
    }
}

void controls_stand_in(X86* c) {
    if (g_bypass) {
        g_original_controls(c);
        return;
    }

    Control& k = Control::of(c);
    Phase p;
    std::vector<uint32_t> controls;
    std::vector<ActiveFields> watched;
    const auto start = std::chrono::steady_clock::now();
    if (poses_installed()) {
        plan_poses(k, k.cpu.r[R_ECX]);
    }

    const int fallback = plan_controls(k, p, controls, watched);
    const auto planned = std::chrono::steady_clock::now();
    if (fallback < 0 && g_threads == 1) { // the original loop where a parallel run would be: the reference
        count(0, &p, -1);
        run_original(k);
        g_stats[0].plan_us += std::chrono::duration<double, std::micro>(planned - start).count();
        g_stats[0].run_us +=
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - planned).count();
        return;
    }

    count(0, &p, fallback);
    if (fallback >= 0) {
        settle_poses(k);
        g_original_controls(c);
        return;
    }

    if (g_mode == Mode::verify && (++g_calls[0] & (g_verify_every - 1)) == 0) {
        settle_poses(k);
        verify(k, 0, [&] {
            parallel_controls(k, p, controls, watched);
            settle_samples(k);
        });
        return;
    }

    if (p.settle_all) {
        settle_poses(k);
    }

    for (Pose* pose : p.settle) {
        settle_pose(k, *pose);
    }

    parallel_controls(k, p, controls, watched);
    const auto done = std::chrono::steady_clock::now();
    g_stats[0].plan_us += std::chrono::duration<double, std::micro>(planned - start).count();
    g_stats[0].run_us += std::chrono::duration<double, std::micro>(done - planned).count();
}

void models_stand_in(X86* c) {
    if (g_bypass) {
        g_original_models(c);
        return;
    }

    Control& k = Control::of(c);
    Phase p;
    std::vector<uint32_t> models;
    const auto start = std::chrono::steady_clock::now();
    const int fallback = plan_models(k, p, models);
    const auto planned = std::chrono::steady_clock::now();
    if (fallback < 0 && g_threads == 1) { // the original loop where a parallel run would be: the reference
        count(1, &p, -1);
        run_original(k);
        g_stats[1].plan_us += std::chrono::duration<double, std::micro>(planned - start).count();
        g_stats[1].run_us +=
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - planned).count();
        return;
    }

    count(1, &p, fallback);
    if (fallback >= 0) {
        settle_samples(k);
        forget_worlds(k, p.scene);
        g_original_models(c);
        return;
    }

    if (g_mode == Mode::verify && (++g_calls[1] & (g_verify_every - 1)) == 0) {
        settle_samples(k);
        forget_worlds(k, p.scene);
        verify(k, 1, [&] {
            parallel_models(k, p);
            settle_poses(k);
        });
        return;
    }

    parallel_models(k, p);
    const auto done = std::chrono::steady_clock::now();
    g_stats[1].plan_us += std::chrono::duration<double, std::micro>(planned - start).count();
    g_stats[1].run_us += std::chrono::duration<double, std::micro>(done - planned).count();
}
}

void install_granny_threads(Control& control) {
    const char* setting = std::getenv("SACRED_GRANNY_THREADS");
    char automatic[4];
    if (!setting || !*setting) {
        // Unset: half the host's cores, 2 to 6 (8 gains no more than 6); nothing on a host with fewer than 4.
        const unsigned cores = std::thread::hardware_concurrency();
        if (cores < 4) {
            return;
        }

        std::snprintf(automatic, sizeof automatic, "%u", std::min(6u, cores / 2));
        setting = automatic;
    }

    if (!std::strcmp(setting, "0")) {
        return;
    }

    const char* number = setting;
    g_mode = Mode::on;
    if (!std::strncmp(setting, "verify", 6)) {
        g_mode = Mode::verify;
        number = setting[6] == ':' ? setting + 7 : "2";
    }

    char* rest = nullptr;
    g_threads = unsigned(std::strtoul(number, &rest, 10));
    if (g_mode == Mode::verify && rest && *rest == ':') {
        const unsigned every = unsigned(std::strtoul(rest + 1, nullptr, 10));
        g_verify_every = every && !(every & (every - 1)) ? every : 64;
    }

    // Never more threads than the host has cores.
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    if (g_threads > cores) {
        g_threads = cores;
    }

    if (g_threads == 1 && setting != std::string("1")) {
        std::fprintf(stderr, "GRANNY_THREADS off: one core\n");
        g_mode = Mode::off;
        return;
    }

    if (g_threads < 1 || g_threads > 8 || (g_threads == 1 && g_mode == Mode::verify)) {
        std::fprintf(stderr, "GRANNY_THREADS ignored: SACRED_GRANNY_THREADS=%s (1..8 or verify:2..8)\n", setting);
        g_mode = Mode::off;
        return;
    }

    uint32_t hash = 0x811c9dc5u;
    for (const auto& range : pinned_code) {
        std::vector<uint8_t> code(range[1]);
        try {
            control.memory.read(range[0], code.data(), code.size());
        } catch (const GuestFault&) {
            hash = 0;
            break;
        }

        for (uint8_t byte : code) {
            hash = (hash ^ byte) * 0x01000193u;
        }
    }

    if (hash != pinned_hash) {
        std::fprintf(stderr, "GRANNY_THREADS off: granny.dll is not the build this was written for (%08x)\n", hash);
        g_mode = Mode::off;
        return;
    }

    g_pool = new Pool;
    if (g_threads > 1) {
        g_pool->start(control, g_threads - 1);
    }
    g_original_controls = control.replace_entry(control_loop, controls_stand_in);
    g_original_models = control.replace_entry(model_loop, models_stand_in);
    const char* const poses =
        g_threads > 1 && install_poses(control, g_mode == Mode::verify) ? ", poses on demand" : "";
    if (g_mode == Mode::verify) {
        std::fprintf(stderr, "GRANNY_THREADS threads=%u%s, every %uth update checked against the original in a fork\n",
                     g_threads, poses, g_verify_every);
    } else {
        std::fprintf(stderr, "GRANNY_THREADS threads=%u%s\n", g_threads, poses);
    }
}
}
