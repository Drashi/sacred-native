// The animation update (threads.cpp) without the work for models nobody looks at.
//
// GrannyAdvanceTime poses every model of the scene: each control samples its animation into the local matrices of
// the model's bones ([bone+0xac]), then the world matrices ([bone+0xec]) are computed from them. In a town more than
// half of the models are off the screen, and their bones are not read before the next update overwrites them. Such a
// model rests: the update notes what it leaves out, and the first reader of its bones makes up for it.
//
// What is left out, and why making up for it later gives the original's bytes:
//   sampling  FUN_1001b270(tracks; map, double time, float weight), called by FUN_1001aa90 for the tracks from 1 on:
//             it reads the binding's tracks and the control's map ([control+0x6c]: rest transforms and bone
//             pointers), both constant while the control lives, and writes the local matrices of the mapped bones.
//             With weight 1 it overwrites them, so a later sampling by the same control makes an earlier one
//             obsolete; only that case is left out. A sampling with another weight, or by another control, blends
//             with what is there: what was left out is made up for first, then it runs. The root track (track 0) is
//             never left out: it moves the model.
//   world     FUN_10021690 for each bone, from its local matrix and the world matrix of its parent bone: every bone
//             of the model, in order, so the next update makes it obsolete. The root bone's local matrix changes in
//             between (GrannySetSequencePosition, GrannySetSequenceOrientationM, the root track of the next update):
//             it is noted, and put in place for the computation. A model attached to another one ([model+0x74])
//             reads the world matrix of that model's bone, which is made up for first; until the next update it is
//             that of the same update.
// Who reads the bones, or changes what the noted work reads:
//   FUN_1001e660  the deform of a mesh (rendering, shadows): the world matrices of its skeleton argument's model
//   GrannyGetBoneState: a bone of the model of its sequence argument
//   FUN_1001ae60  the destructor of an animation control (its vtable's first entry): its binding and map go away
//   exports       every other export of granny.dll except those below, which do not reach the bones: everything is
//                 made up for before they run. Only such an export destroys a model.
// The stand-ins sit where the generated code asks the dispatch table: exports, vtable entries, and the functions with
// a stand-in in native.c. FUN_1001b270 is not one of them (its one caller calls it directly), so the caller,
// FUN_1001aa90, has the stand-in: it does the rest of that function with the same guest calls.
// A control that writes bones outside its own model, or its root bone through a later track, and pose controls
// (FUN_10019e20): plan_controls has the models concerned made up for, and lets none of their controls rest.
//
// The same stand-ins say when the skeletons and the controls' maps may have changed, so the plan of an update
// (threads.cpp) reads them once and not at every update.
//
// A model rests when its bones were not read during the last updates. Reading them on the game thread costs more than
// posing them on the helper threads, so a model that is drawn is posed ahead as before.
//
// SACRED_GRANNY_POSES=0 poses every model. With SACRED_GRANNY_THREADS=verify each piece of work left out is also done
// at once, its result kept aside and the bones put back; whoever makes up for it later compares (GRANNY_POSES_VERIFY).
#include "poses.h"
#include "guest.h"
#include "native.h"
#include "../cpu/x87.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>

namespace sacred::granny {
namespace {
constexpr uint32_t image_base = 0x10000000u;
constexpr uint32_t advance_animation = 0x1001aa90u, sample_tracks = 0x1001b270u, bone_world = 0x10021690u,
                   deform = 0x1001e660u, bone_state = 0x1002c6b0u, destroy_control = 0x1001ae60u;
constexpr uint32_t copy_binding = 0x100043b0u, release_binding = 0x10005370u, root_motion = 0x1001b390u,
                   root_sample = 0x1001ba50u, rebase = 0x10020e10u, blend = 0x10020af0u;
constexpr uint32_t scenes = 0x1006cba4u;                                  // the tree of scenes by handle
constexpr uint32_t after_sample = 0x1001aaf8u, after_world = 0x100084afu; // return addresses in the original code
constexpr uint32_t one = 0x3f800000u;
constexpr uint32_t recent = 3; // updates; a frame may have more than one (the world and a figure in a window)
// The code the argument above is about, beside threads.cpp's: (address, length) pairs, FNV-1a over them in order.
constexpr uint32_t pinned_code[][2] = {
    {advance_animation, 0x14f}, {sample_tracks, 0xfc}, {bone_world, 0x35},  {deform, 0x3d5},      {bone_state, 0x20b},
    {copy_binding, 0x26},       {root_motion, 0x67f},  {root_sample, 0x3e}, {rebase, 0x2bc},      {blend, 0x275},
    {0x10008f80u, 0x30},        {0x1001b120u, 0x14c},  {0x1001ad70u, 0x5f}, {0x100083a0u, 0x4d},  {0x10008400u, 0x59},
    {0x10034200u, 0x542},       {0x10035210u, 0x264},  {0x10008e60u, 0x7c}, {0x1002f960u, 0x14e}, {0x1001f4f0u, 0x1d},
    {0x1005cb70u, 12},
};
constexpr uint32_t pinned_hash = 0xa361db14u;
// The exports that leave the bones alone, or read them through FUN_1001e660.
constexpr std::string_view harmless[] = {
    "GrannyAddControlledAnimation",
    "GrannyAdvanceTime",
    "GrannyAllowTextureFormat",
    "GrannyExplainErrorCode",
    "GrannyGetAnimationParameter",
    "GrannyGetBoneCount",
    "GrannyGetBoneIndexFromName",
    "GrannyGetCurrentTime",
    "GrannyGetExpiredTexturesLeft",
    "GrannyGetNewTexturesLeft",
    "GrannyGetNextExpiredTextureCookie",
    "GrannyGetRenderingStatesLeft",
    "GrannyLockNextNewTexture",
    "GrannyLockNextRenderingState",
    "GrannyLockSequenceForRendering",
    "GrannyReleaseControlledAnimation",
    "GrannyRemoveControlledAnimation",
    "GrannySetAnimationParameter",
    "GrannySetSequenceOrientationM",
    "GrannySetSequencePosition",
    "GrannyUnlockNewTexture",
    "GrannyUnlockRendering",
    "GrannyUnlockRenderingState",
};

bool g_installed = false, g_verify = false;
std::unordered_map<uint32_t, Pose> g_poses; // by model; changed only between the parallel parts
std::vector<Pose*> g_planned;               // the models of the scene being updated
uint32_t g_update = 0;                      // counts plan_poses
std::atomic<bool> g_pending{false};         // something may be left out
uint16_t g_fpu_cw = 0x37f;                  // the game's during the update
thread_local Pose* t_pose = nullptr;        // Advancing
thread_local bool t_rest = false;
GrannyRegion g_advance_animation, g_deform, g_bone_state, g_destroy_control;
struct Export {
    GrannyRegion original = nullptr;
    std::string name;
    unsigned long settled = 0; // calls that had something to make up for
};
std::unordered_map<uint32_t, Export> g_exports;
uint32_t g_skeletons = 1;                        // changes when an export runs that may open, close or attach a model
std::unordered_map<uint32_t, TrackMap> g_inside; // by control: stays_in_model

struct Stats {
    unsigned long updates = 0, models = 0, resting = 0, settle_all = 0;
    std::atomic<unsigned long> samples{0}, worlds{0}, samples_made{0}, worlds_made{0}, verified{0}, different{0};
};
Stats g_stats;

struct Bones {
    uint32_t begin, count, root;
    uint32_t bytes() const { return count * bone_stride; }
    uint32_t root_local() const { return begin + root * bone_stride + 0xac; }
};

Bones bones_of(Memory& m, uint32_t model) {
    return {rd32(m, model + 0x18), rd32(m, model + 0x10), rd32(m, model + 0xc)};
}

std::vector<uint8_t> bone_bytes(Memory& m, const Bones& b) {
    std::vector<uint8_t> out(b.bytes());
    m.read(b.begin, out.data(), out.size());
    return out;
}

// Runs guest functions below the current frame of k and leaves its registers as they were.
class Aside {
public:
    explicit Aside(Control& k) : k_(k), saved_(k.cpu), no_yield_(k.no_yield) {
        k.no_yield = true;
        x87_finit(&k.cpu);
        k.cpu.fpu_cw = g_fpu_cw;
        esp = (saved_.r[R_ESP] & ~7u) - 0x40;
    }

    ~Aside() {
        const uint16_t sticky = uint16_t(k_.cpu.fpu_sw & 0x3fu);
        k_.cpu = saved_;
        k_.cpu.fpu_sw |= sticky;
        k_.no_yield = no_yield_;
    }

    Aside(const Aside&) = delete;
    Aside& operator=(const Aside&) = delete;
    uint32_t esp;

private:
    Control& k_;
    X86 saved_;
    bool no_yield_;
};

// Verification: the bone records of a model against what the original update left. The root bone's local matrix is
// never left out; `world` false compares the local matrices only.
void compare(Memory& m, const Pose& p, bool world) {
    const Bones b = bones_of(m, p.model);
    const std::vector<uint8_t> now = bone_bytes(m, b);
    ++g_stats.verified;
    if (now.size() == p.expected.size()) {
        bool same = true;
        for (uint32_t i = 0; i < b.count && same; ++i) {
            const uint32_t at = i * bone_stride, from = at + (i == b.root ? 0xec : 0xac);
            const uint32_t to = at + (world ? bone_stride : 0xec);
            same = !std::memcmp(now.data() + from, p.expected.data() + from, to - from);
        }

        if (same) {
            return;
        }
    }

    if (++g_stats.different <= 8) {
        std::fprintf(stderr, "GRANNY_POSES_VERIFY model %08x bones=%u differs from the original update (%s)\n", p.model,
                     b.count, world ? "world" : "local");
    }
}

void make_sample(Control& k, uint32_t esp, Pose& p) {
    call(k, esp, sample_tracks, after_sample, p.tracks, {p.map, p.time_lo, p.time_hi, p.weight});
    p.control = 0;
    ++g_stats.samples_made;
    if (g_verify) {
        compare(k.memory, p, false);
        if (!p.world) {
            p.expected.clear();
        }
    }
}

void make_world(Control& k, uint32_t esp, Pose& p) {
    Memory& m = k.memory;
    const Bones b = bones_of(m, p.model);
    uint32_t root[16];
    m.read(b.root_local(), root, sizeof root);
    m.write(b.root_local(), p.root, sizeof p.root);
    for (uint32_t i = 0; i < b.count; ++i) {
        call(k, esp, bone_world, after_world, b.begin + i * bone_stride, {});
    }

    m.write(b.root_local(), root, sizeof root);
    p.world = false;
    ++g_stats.worlds_made;
    if (g_verify) {
        compare(m, p, true);
        p.expected.clear();
    }
}

void settle(Control& k, uint32_t esp, Pose& p, unsigned depth = 0) {
    if (p.world && depth < 64) {
        if (const uint32_t parent = rd32(k.memory, p.model + 0x74)) {
            if (Pose* q = pose_of(parent)) {
                settle(k, esp, *q, depth + 1);
            }
        }
    }

    if (p.control) {
        make_sample(k, esp, p);
    }

    if (p.world) {
        make_world(k, esp, p);
    }
}

// The bones of `model` are about to be read.
void want(Control& k, uint32_t model) {
    Pose* p = pose_of(model);
    if (!p) {
        return;
    }

    p->read = rd32(k.memory, frame_counter);
    settle_pose(k, *p);
}

// FUN_1001aa90(this control; double, double, double time, float weight): the arguments of the root track's motion,
// then those of a sampling.
void advance_animation_stand_in(X86* c) {
    Pose* const p = t_pose;
    if (!p || (!t_rest && !p->control)) {
        g_advance_animation(c);
        return;
    }

    Control& k = Control::of(c);
    Memory& m = k.memory;
    const uint32_t entry = c->r[R_ESP], control = c->r[R_ECX], model = p->model;
    if (!rd8(m, model + 0x6c)) {
        g_advance_animation(c); // returns at once
        return;
    }

    uint32_t arg[7];
    m.read(entry + 4, arg, sizeof arg);
    const uint32_t weight = arg[6];
    if (p->control && (p->control != control || weight != one)) {
        settle_sample(k, *p);
    }

    if (!t_rest || weight != one) {
        p->control = 0; // overwritten
        g_advance_animation(c);
        return;
    }

    const uint32_t local = entry - 0x4c, binding = entry - 0x5c, esp = (entry & ~7u) - 0x80;
    call(k, esp, copy_binding, 0x1001aac9u, binding, {control + 0x60});
    const uint32_t tracks = rd32(m, binding + 12);
    p->control = control;
    p->tracks = tracks;
    p->map = control + 0x6c;
    p->time_lo = arg[4];
    p->time_hi = arg[5];
    p->weight = weight;
    ++g_stats.samples;
    g_pending = true;
    const Bones b = bones_of(m, model);
    if (g_verify) {
        const std::vector<uint8_t> before = bone_bytes(m, b);
        call(k, esp, sample_tracks, after_sample, tracks, {p->map, p->time_lo, p->time_hi, p->weight});
        p->expected = bone_bytes(m, b);
        m.write(b.begin, before.data(), before.size());
    }

    // The root track: its motion between the old and the new time added to the root bone, or its place at the new time.
    static constexpr uint32_t identity[16] = {0, 0, 0, 0, 0, 0, one, one, 0, 0, 0, one, 0, 0, 0, one};
    m.write(local, identity, sizeof identity);
    const bool moves = rd8(m, model + 0x6d) != 0;
    const uint32_t found =
        moves ? call(k, esp, root_motion, 0x1001ab57u, tracks, {arg[0], arg[1], arg[2], arg[3], local, 1})
              : call(k, esp, root_sample, 0x1001ab6eu, tracks, {arg[4], arg[5], local, 1});
    if (found & 0xff) {
        if (!moves) {
            uint32_t place[16];
            m.read(model + 0x1c, place, sizeof place);
            m.write(b.root_local(), place, sizeof place);
        }

        call(k, esp, rebase, 0x1001aba5u, local, {b.root_local()});
        call(k, esp, blend, 0x1001abb9u, b.root_local(), {weight, local});
    }

    call(k, esp, release_binding, 0x1001abcau, binding, {});
    c->r[R_ECX] = rd32(m, k.cpu.fs_base);
    c->eip = rd32(m, entry);
    c->r[R_ESP] = entry + 4 + sizeof arg;
}

void deform_stand_in(X86* c) {
    Control& k = Control::of(c);
    want(k, rd32(k.memory, rd32(k.memory, c->r[R_ESP] + 4)));
    g_deform(c);
}

// The value of `key` in one of granny.dll's trees (FUN_1002f960, without its splaying): 0 when it is not there.
uint32_t tree_value(Memory& m, uint32_t node, uint32_t key) {
    for (unsigned depth = 0; node && depth < 100000; ++depth) {
        const uint32_t at = rd32(m, node + 12);
        if (at == key) {
            return rd32(m, node + 16);
        }

        node = rd32(m, node + (at > key ? 4 : 8));
    }

    return 0;
}

// GrannyGetBoneState(scene, sequence, ...), looked up as FUN_1002c6b0 and FUN_10035210 do. A handle that is not there,
// which the game passes now and then, gets an error (6) from the original, before it reaches any bone.
void bone_state_stand_in(X86* c) {
    Control& k = Control::of(c);
    Memory& m = k.memory;
    const uint32_t esp = c->r[R_ESP], scene = tree_value(m, rd32(m, scenes), rd32(m, esp + 4));
    const uint32_t sequence = scene ? tree_value(m, rd32(m, scene + 0x98), rd32(m, esp + 8)) : 0;
    if (sequence) {
        want(k, rd32(m, sequence));
    }

    g_bone_state(c);
    if (g_verify && !sequence && c->r[R_EAX] == 0) {
        ++g_stats.different;
        std::fprintf(stderr, "GRANNY_POSES_VERIFY a sequence the lookup did not find\n");
    }
}

void destroy_control_stand_in(X86* c) {
    if (g_pending) {
        Control& k = Control::of(c);
        const uint32_t control = c->r[R_ECX];
        Pose* p = pose_of(rd32(k.memory, control + 0x68));
        if (p && p->control == control) {
            settle_sample(k, *p);
        }
    }

    g_inside.erase(c->r[R_ECX]);
    g_destroy_control(c);
}

void export_stand_in(X86* c) {
    Export& called = g_exports.at(c->eip);
    called.settled += g_pending;
    settle_poses(Control::of(c));
    ++g_skeletons;
    g_inside.clear();
    called.original(c);
}

// Every export of the mapped granny.dll that is not harmless gets export_stand_in.
void install_exports(Control& control) {
    Memory& m = control.memory;
    const uint32_t directory = image_base + rd32(m, image_base + rd32(m, image_base + 0x3c) + 0x78);
    const uint32_t names = rd32(m, directory + 0x18), functions = image_base + rd32(m, directory + 0x1c),
                   name_table = image_base + rd32(m, directory + 0x20),
                   ordinals = image_base + rd32(m, directory + 0x24);
    for (uint32_t i = 0; i < names; ++i) {
        std::string name;
        for (uint32_t a = image_base + rd32(m, name_table + 4 * i); name.size() < 128; ++a) {
            const char ch = char(rd8(m, a));
            if (!ch) {
                break;
            }

            name += ch;
        }

        // _GrannyAdvanceTime@12
        std::string_view plain = name;
        plain.remove_prefix(!plain.empty() && plain[0] == '_');
        plain = plain.substr(0, plain.find('@'));
        const uint32_t entry = image_base + rd32(m, functions + 4 * rd16(m, ordinals + 2 * i));
        if (std::find(std::begin(harmless), std::end(harmless), plain) != std::end(harmless) || entry == bone_state ||
            g_exports.count(entry)) {
            continue;
        }

        try {
            g_exports[entry] = {control.replace_entry(entry, export_stand_in), std::string(plain)};
        } catch (const GuestFault&) {
            g_exports.erase(entry); // not generated: it cannot run at all
        }
    }
}
}

bool poses_installed() {
    return g_installed;
}

Pose* pose_of(uint32_t model) {
    const auto it = g_poses.find(model);
    return it == g_poses.end() ? nullptr : &it->second;
}

bool resting(const Pose* pose) {
    return pose && pose->resting == g_update;
}

bool stays_in_model(uint32_t control, const TrackMap& map) {
    const auto it = g_inside.find(control);
    return it != g_inside.end() && it->second == map;
}

void note_stays_in_model(uint32_t control, const TrackMap& map) {
    if (g_installed) { // else nothing says when it changes
        g_inside[control] = map;
    }
}

bool parents_in_model(const Pose& pose) {
    return pose.parents == g_skeletons;
}

void note_parents_in_model(Pose& pose) {
    pose.parents = g_skeletons;
}

void plan_poses(Control& k, uint32_t scene) {
    Memory& m = k.memory;
    const uint32_t now = rd32(m, frame_counter), head = scene + 0x10;
    g_fpu_cw = k.cpu.fpu_cw;
    ++g_update;
    ++g_stats.updates;
    if (g_poses.size() > 4 * g_planned.size() + 1000) { // mostly models that are gone
        settle_poses(k);
        g_poses.clear();
    }

    g_planned.clear();
    // The scene's models and those they are attached to. Models attached to each other rest together.
    for (uint32_t node = rd32(m, head), n = 0; node != head && n < 100000; node = rd32(m, node), ++n) {
        const size_t first = g_planned.size();
        bool read = false;
        for (uint32_t model = rd32(m, node + 8) & ~3u, depth = 0; model && depth < 64;
             model = rd32(m, model + 0x74), ++depth) {
            const auto [it, fresh] = g_poses.try_emplace(model);
            Pose& p = it->second;
            if (fresh) {
                p.model = model;
                p.read = now;
            }

            read = read || now - p.read <= recent;
            g_planned.push_back(&p);
        }

        Pose* const top = g_planned.empty() ? nullptr : g_planned.back();
        for (size_t i = first; i < g_planned.size(); ++i) {
            g_planned[i]->top = top;
        }

        if (read) {
            top->wanted = g_update;
        }
    }

    for (Pose* p : g_planned) {
        if (p->top->wanted != g_update && p->resting != g_update) {
            p->resting = g_update;
            ++g_stats.resting;
        }
    }

    g_stats.models += g_planned.size();
}

Advancing::Advancing(Pose* pose, bool rest) {
    t_pose = pose;
    t_rest = rest;
}

Advancing::~Advancing() {
    t_pose = nullptr;
}

bool rest_world(Control& k, uint32_t esp, Pose& p, unsigned depth) {
    Memory& m = k.memory;
    const uint32_t now = rd32(m, frame_counter);
    if (!rd8(m, p.model + 0x6c) || rd32(m, p.model + 0x78) == now || depth > 64) {
        return false;
    }

    m.store32(p.model + 0x78, now);
    const uint32_t parent = rd32(m, p.model + 0x74);
    Pose* const above = parent ? pose_of(parent) : nullptr;
    if (above) {
        rest_world(k, esp, *above, depth + 1);
    }

    const Bones b = bones_of(m, p.model);
    if (!b.count) {
        return true;
    }

    m.read(b.root_local(), p.root, sizeof p.root);
    p.world = true;
    ++g_stats.worlds;
    g_pending = true;
    if (g_verify) {
        // The original's work, on the bones as it would have them; then the bones as they were.
        const std::vector<uint8_t> before = bone_bytes(m, b);
        std::vector<uint8_t> above_before;
        if (p.control && p.expected.size() == before.size()) {
            m.write(b.begin, p.expected.data(), p.expected.size());
            m.write(b.root_local(), p.root, sizeof p.root);
        }

        if (above && above->world) {
            above_before = bone_bytes(m, bones_of(m, above->model));
            m.write(bones_of(m, above->model).begin, above->expected.data(), above->expected.size());
        }

        for (uint32_t i = 0; i < b.count; ++i) {
            call(k, esp, bone_world, after_world, b.begin + i * bone_stride, {});
        }

        p.expected = bone_bytes(m, b);
        m.write(b.begin, before.data(), before.size());
        if (!above_before.empty()) {
            m.write(bones_of(m, above->model).begin, above_before.data(), above_before.size());
        }
    }

    return true;
}

void settle_sample(Control& k, Pose& pose) {
    if (pose.control) {
        Aside aside(k);
        make_sample(k, aside.esp, pose);
    }
}

void settle_pose(Control& k, Pose& pose) {
    if (pose.control || pose.world) {
        Aside aside(k);
        settle(k, aside.esp, pose);
    }
}

void settle_samples(Control& k) {
    if (g_pending) {
        Aside aside(k);
        for (auto& [model, pose] : g_poses) {
            if (pose.control) {
                make_sample(k, aside.esp, pose);
            }
        }
    }
}

void settle_poses(Control& k) {
    if (!g_pending) {
        return;
    }

    Aside aside(k);
    ++g_stats.settle_all;
    for (auto& [model, pose] : g_poses) {
        settle(k, aside.esp, pose);
    }

    g_pending = false;
}

void forget_worlds(Control& k, uint32_t scene) {
    Memory& m = k.memory;
    const uint32_t head = scene + 0x10;
    for (uint32_t node = rd32(m, head), n = 0; node != head && n < 100000; node = rd32(m, node), ++n) {
        for (uint32_t model = rd32(m, node + 8) & ~3u, depth = 0; model && depth < 64;
             model = rd32(m, model + 0x74), ++depth) {
            if (Pose* p = pose_of(model)) {
                p->world = false;
            }
        }
    }
}

void report_poses() {
    const Stats& s = g_stats;
    if (!s.updates) {
        return;
    }

    std::fprintf(stderr,
                 "GRANNY_POSES updates=%lu models=%.1f resting=%.1f left out: samples=%.1f worlds=%.1f made up for: "
                 "samples=%.2f worlds=%.2f (per update) all_at_once=%lu\n",
                 s.updates, double(s.models) / double(s.updates), double(s.resting) / double(s.updates),
                 double(s.samples) / double(s.updates), double(s.worlds) / double(s.updates),
                 double(s.samples_made) / double(s.updates), double(s.worlds_made) / double(s.updates), s.settle_all);
    std::fprintf(stderr, "GRANNY_POSES all at once for:");
    for (const auto& [entry, e] : g_exports) {
        if (e.settled) {
            std::fprintf(stderr, " %s=%lu", e.name.c_str(), e.settled);
        }
    }

    std::fputc('\n', stderr);
    if (g_verify) {
        std::fprintf(stderr, "GRANNY_POSES_VERIFY compared=%lu different=%lu\n", s.verified.load(), s.different.load());
    }
}

bool install_poses(Control& control, bool verify) {
    const char* setting = std::getenv("SACRED_GRANNY_POSES");
    if (setting && !std::strcmp(setting, "0")) {
        return false;
    }

    uint32_t hash = 0x811c9dc5u;
    for (const auto& range : pinned_code) {
        std::vector<uint8_t> code(range[1]);
        try {
            control.memory.read(range[0], code.data(), code.size());
        } catch (const GuestFault&) {
            return false;
        }

        for (uint8_t byte : code) {
            hash = (hash ^ byte) * 0x01000193u;
        }
    }

    if (hash != pinned_hash) {
        std::fprintf(stderr, "GRANNY_POSES off: granny.dll is not the build this was written for (%08x)\n", hash);
        return false;
    }

    g_verify = verify;
    g_advance_animation = control.replace_entry(advance_animation, advance_animation_stand_in);
    g_deform = control.replace_entry(deform, deform_stand_in);
    g_bone_state = control.replace_entry(bone_state, bone_state_stand_in);
    g_destroy_control = control.replace_entry(destroy_control, destroy_control_stand_in);
    install_exports(control);
    g_installed = true;
    return true;
}
}
