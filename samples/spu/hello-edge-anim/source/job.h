#pragma once
// What the PPU gives to the SPU for one figure.
#include <stdint.h>
#include <edge/anim/edgeanim_structs_ps3.h>

enum { JOINTS = 17, CHANNELS = 2, ROOM = 20 };      // ROOM: for joints, a multiple of four
enum { BRANCHES = 12, LEAVES = 12 };

struct __attribute__((aligned(128))) Job {
    EdgeAnimBlendBranch branches[BRANCHES];
    EdgeAnimBlendLeaf leaves[LEAVES];
    EdgeAnimMirrorPair mirror[12];
    EdgeAnimJointTransform place;       // of the figure in the world
    EdgeAnimPpuContext context;
    uint32_t root;                      // index and EDGE_ANIM_BLEND_TREE_INDEX_
    uint32_t mirror_pairs;
    uint32_t skeleton, skeleton_size;   // in main memory
    uint32_t poses;                     // in the local store, 3 at least
    // The answer.
    uint32_t failed;
    uint32_t ticks, ticks_world;
    EdgeAnimJointTransform joints[ROOM];
    float channels[4];
    uint8_t weights[ROOM], channel_weights[12];
    float world[ROOM][12];              // three rows for each joint
};
