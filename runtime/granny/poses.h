#pragma once
#include "../process/control.h"
#include <cstdint>
#include <vector>

// Models whose bones nobody reads are not posed (runtime/granny/poses.cpp holds the argument).
namespace sacred::granny {
struct Pose {
    uint32_t model = 0;
    uint32_t read = 0;    // the frame counter when its bones were last read
    uint32_t resting = 0; // the update that may leave it out
    Pose* top = nullptr;  // the model it is attached to in the end, or itself
    uint32_t wanted = 0;  // of a top: the update in which one of its models was read lately
    // The sampling left out: the control and the arguments of its FUN_1001b270. No control: none.
    uint32_t control = 0, tracks = 0, map = 0, time_lo = 0, time_hi = 0, weight = 0;
    // World matrices left out, and the root bone's local matrix they are to be computed from.
    bool world = false;
    uint32_t root[16] = {};
    uint32_t parents = 0;          // the state of the skeletons in which every bone's parent was one of its own bones
    std::vector<uint8_t> expected; // verification: the bone records the original update leaves
};

// Installs the stand-ins; false when the mapped code is not the one they were written for. With `verify` every
// pose worked out later is compared with what the original update left.
bool install_poses(Control& control, bool verify);
bool poses_installed();

// At the start of an update of `scene`: which of its models rest.
void plan_poses(Control& k, uint32_t scene);
Pose* pose_of(uint32_t model);
bool resting(const Pose* pose);

// What the plan of an update found out by reading every bone and track map, kept until something can change it: a
// control whose mapped bones are all of its own model and not the root bone, a model whose bones' parents are its own.
struct TrackMap {
    uint32_t bones, count, model_bones;
    bool operator==(const TrackMap& o) const {
        return bones == o.bones && count == o.count && model_bones == o.model_bones;
    }
};

bool stays_in_model(uint32_t control, const TrackMap& map);
void note_stays_in_model(uint32_t control, const TrackMap& map);
bool parents_in_model(const Pose& pose);
void note_parents_in_model(Pose& pose);

// Around the advance of a control of the pose's model on this thread; with `rest` its sampling may be left out.
struct Advancing {
    Advancing(Pose* pose, bool rest);
    ~Advancing();
};

// FUN_10008460 for a model whose world matrices are left out: false when it has nothing to do for it.
bool rest_world(Control& k, uint32_t esp, Pose& pose, unsigned depth = 0);

// Make up for what was left out: the sampling or all of a model, the sampling or all of every model.
void settle_sample(Control& k, Pose& pose);
void settle_pose(Control& k, Pose& pose);
void settle_samples(Control& k);
void settle_poses(Control& k);
// The world matrices of the scene's models are about to be computed.
void forget_worlds(Control& k, uint32_t scene);
void report_poses();
}
