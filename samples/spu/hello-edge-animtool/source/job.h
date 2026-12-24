#pragma once
// What the PPU gives to the SPU: which animations, and the times to play.
#include <stdint.h>
#include <edge/anim/edgeanim_structs_ps3.h>

enum { JOINTS = 22, CHANNELS = 1, ROOM = 24 };      // ROOM: for joints, a multiple of four
enum { TIMES = 32, BUFFER = 8192 };                 // BUFFER: for the evaluation of one animation

struct __attribute__((aligned(128))) Pose {
    EdgeAnimJointTransform joints[ROOM];
    float channels[4];
    uint8_t zero[112];
};

struct __attribute__((aligned(128))) Job {
    uint32_t animation, header_size;    // in main memory
    uint32_t delta, delta_header_size;  // added to it; 0: none
    uint32_t skeleton, skeleton_size;
    uint32_t poses;                     // TIMES of them, the answer
    uint32_t failed, ticks;
    float times[TIMES];
};
