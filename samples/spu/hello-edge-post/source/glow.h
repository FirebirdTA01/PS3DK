// What the PPU and the SPUs share.
#ifndef GLOW_H
#define GLOW_H

#include <stdint.h>

enum { WIDTH = 1280, HEIGHT = 720, SPUS = 4, HEAP = 160 * 1024 };

// The work of a stage (EdgePostProcessStage::user0).
enum Effect { BRIGHT, ACROSS, DOWN, ADD };

// The stage parameters: loaded into local store by the library.
struct Glow {
    float weights[4];               // of a pixel and those one to three away
    float exposure, least, over;    // what is bright: see edgePostBloomCapture8
    uint32_t strength;              // 255 is all
} __attribute__((aligned(16)));

struct Report {                     // of one SPU
    uint32_t tiles, idle, ended, failed;
} __attribute__((aligned(16)));

#endif
