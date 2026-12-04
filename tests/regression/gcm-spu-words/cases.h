/* gcm-spu-words: the command cases both sides build.  Included by the PPU
 * harness (<cell/gcm.h>) and by the SPU program (<cell/gcm_spu.h>).
 *
 * Every case uses explicit GPU offsets and copies its data by value, so the
 * words do not depend on where the program runs.  The buffers on both sides
 * are 128-byte aligned, so writers whose layout follows the pointer's
 * alignment (inline arrays) see the same alignment.  Each case mixes native
 * header writers with legacy rsx emitters reached through the cellGcm names.
 */
#ifndef GCM_SPU_WORDS_CASES_H
#define GCM_SPU_WORDS_CASES_H

#include <stdint.h>

#define GSW_NCASES     6
#define GSW_BUF_WORDS  1024      /* each case's buffer (the room is BUF_WORDS - 1) */
#define GSW_MAX_WORDS  512       /* words a case may use; the rest is canary */
#define GSW_CANARY     0xdeadbeefu

static const float gsw_scale[4]  = { 640.0f, -360.0f, 0.5f, 0.0f };
static const float gsw_offset[4] = { 640.0f, 360.0f, 0.5f, 0.0f };
static const float gsw_v4[4]     = { 0.25f, -1.5f, 3.0f, 1.0f };
static const float gsw_consts[8] = { 1.0f, 2.0f, 3.0f, 4.0f, -0.5f, 0.125f, 8.0f, 16.0f };
static const uint32_t gsw_inline[6] __attribute__((aligned(16))) = {
    0x3f800000u, 0x00000000u, 0x3f000000u, 0x40000000u, 0xbf800000u, 0x3e800000u };
static const uint16_t gsw_idx16[5] __attribute__((aligned(16))) = { 0, 1, 2, 2, 3 };
static const uint32_t gsw_xfer[3] __attribute__((aligned(16))) = { 0x11223344u, 0x55667788u, 0x99aabbccu };

/* 0: render state (native writers) */
static void gsw_case_state(CellGcmContextData *c)
{
    cellGcmSetClearColor(c, 0xff2040c0u);
    cellGcmSetClearSurface(c, CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_Z);
    cellGcmSetColorMask(c, CELL_GCM_COLOR_MASK_R | CELL_GCM_COLOR_MASK_G | CELL_GCM_COLOR_MASK_B);
    cellGcmSetDepthTestEnable(c, CELL_GCM_TRUE);
    cellGcmSetDepthFunc(c, CELL_GCM_LEQUAL);
    cellGcmSetBlendEnable(c, CELL_GCM_TRUE);
    cellGcmSetBlendFunc(c, CELL_GCM_SRC_ALPHA, CELL_GCM_ONE_MINUS_SRC_ALPHA, CELL_GCM_ONE, CELL_GCM_ZERO);
    cellGcmSetBlendEquation(c, CELL_GCM_FUNC_ADD, CELL_GCM_FUNC_ADD);
    cellGcmSetBlendColor(c, 0x80402010u, 0u);
    cellGcmSetCullFaceEnable(c, CELL_GCM_TRUE);
    cellGcmSetCullFace(c, CELL_GCM_BACK);
    cellGcmSetFrontFace(c, CELL_GCM_CCW);
    cellGcmSetViewport(c, 0, 0, 1280, 720, 0.0f, 1.0f, gsw_scale, gsw_offset);
    cellGcmSetScissor(c, 8, 16, 1264, 688);
    cellGcmSetAlphaTestEnable(c, CELL_GCM_TRUE);
    cellGcmSetAlphaFunc(c, CELL_GCM_GREATER, 0x40u);
    cellGcmSetStencilFunc(c, CELL_GCM_ALWAYS, 1, 0xffu);
    cellGcmSetPolygonOffset(c, 1.5f, -2.0f);
    cellGcmSetLogicOpEnable(c, CELL_GCM_FALSE);
    cellGcmSetShadeMode(c, CELL_GCM_SMOOTH);
}

/* 1: flow control, labels, references (legacy emitters) */
static void gsw_case_flow(CellGcmContextData *c)
{
    cellGcmSetNopCommand(c, 3);
    cellGcmSetReferenceCommand(c, 0x1234u);
    cellGcmSetWriteBackEndLabel(c, 64, 0xcafe0001u);
    cellGcmSetWaitLabel(c, 65, 0xcafe0002u);
    cellGcmSetWriteCommandLabel(c, 66, 0xcafe0003u);
    cellGcmSetJumpCommand(c, 0x00100000u);
    cellGcmSetCallCommand(c, 0x00200040u);
    cellGcmSetReturnCommand(c);
}

/* 2: surface and texture records */
static void gsw_case_surface_texture(CellGcmContextData *c)
{
    CellGcmSurface s;
    CellGcmTexture t;
    uint8_t *p = (uint8_t *)&s;
    for (unsigned i = 0; i < sizeof(s); ++i)
        p[i] = 0;
    s.type = CELL_GCM_SURFACE_PITCH;
    s.antialias = CELL_GCM_SURFACE_CENTER_1;
    s.colorFormat = CELL_GCM_SURFACE_A8R8G8B8;
    s.colorTarget = CELL_GCM_SURFACE_TARGET_0;
    s.colorLocation[0] = CELL_GCM_LOCATION_LOCAL;
    s.colorOffset[0] = 0x00400000u;
    s.colorPitch[0] = 5120;
    for (int i = 1; i < 4; ++i) {
        s.colorLocation[i] = CELL_GCM_LOCATION_LOCAL;
        s.colorPitch[i] = 64;
    }
    s.depthFormat = CELL_GCM_SURFACE_Z24S8;
    s.depthLocation = CELL_GCM_LOCATION_LOCAL;
    s.depthOffset = 0x00800000u;
    s.depthPitch = 5120;
    s.width = 1280;
    s.height = 720;
    cellGcmSetSurface(c, &s);

    p = (uint8_t *)&t;
    for (unsigned i = 0; i < sizeof(t); ++i)
        p[i] = 0;
    t.format = CELL_GCM_TEXTURE_A8R8G8B8 | CELL_GCM_TEXTURE_LN;
    t.mipmap = 1;
    t.dimension = CELL_GCM_TEXTURE_DIMENSION_2;
    t.remap = 0xaae4u;
    t.width = 256;
    t.height = 128;
    t.depth = 1;
    t.location = CELL_GCM_LOCATION_LOCAL;
    t.pitch = 1024;
    t.offset = 0x00c00000u;
    cellGcmSetTexture(c, 3, &t);
    cellGcmSetTextureControl(c, 3, CELL_GCM_TRUE, 0, 12 << 8, CELL_GCM_TEXTURE_MAX_ANISO_1);
    cellGcmSetTextureFilter(c, 3, 0, CELL_GCM_TEXTURE_LINEAR_LINEAR, CELL_GCM_TEXTURE_LINEAR,
                            CELL_GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    cellGcmSetTextureAddress(c, 3, CELL_GCM_TEXTURE_WRAP, CELL_GCM_TEXTURE_CLAMP_TO_EDGE,
                             CELL_GCM_TEXTURE_CLAMP_TO_EDGE, CELL_GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
                             CELL_GCM_TEXTURE_ZFUNC_NEVER, 0);
    cellGcmSetInvalidateTextureCache(c, CELL_GCM_INVALIDATE_TEXTURE);
}

/* 3: vertex input and draws, including inline data */
static void gsw_case_draw(CellGcmContextData *c)
{
    cellGcmSetVertexDataArray(c, 0, 0, 16, 4, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL, 0x00010000u);
    cellGcmSetVertexDataArray(c, 3, 0, 8, 2, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_MAIN, 0x00020010u);
    cellGcmSetVertexData4f(c, 7, gsw_v4);
    cellGcmSetInvalidateVertexCache(c);
    cellGcmSetDrawArrays(c, CELL_GCM_PRIMITIVE_TRIANGLES, 0, 300);
    cellGcmSetDrawIndexArray(c, CELL_GCM_PRIMITIVE_TRIANGLE_STRIP, 1000,
                             CELL_GCM_DRAW_INDEX_ARRAY_TYPE_16, CELL_GCM_LOCATION_LOCAL, 0x00030000u);
    cellGcmSetDrawInlineArray(c, CELL_GCM_PRIMITIVE_POINTS, 6, gsw_inline);
    cellGcmSetDrawInlineIndexArray16(c, CELL_GCM_PRIMITIVE_TRIANGLES, 0, 5, gsw_idx16);
}

/* 4: program constants and an inline transfer */
static void gsw_case_consts(CellGcmContextData *c)
{
    cellGcmSetVertexProgramParameterBlock(c, 12, 2, gsw_consts);
    cellGcmInlineTransfer(c, 0x00000140u, gsw_xfer, 3, CELL_GCM_LOCATION_LOCAL);
    cellGcmSetPointSize(c, 4.0f);
}

/* 5: unchecked forms */
static void gsw_case_unsafe(CellGcmContextData *c)
{
    cellGcmSetClearColorUnsafe(c, 0x01020304u);
    cellGcmSetDepthFuncUnsafe(c, CELL_GCM_LESS);
    cellGcmSetDepthBoundsUnsafe(c, 0.25f, 0.75f);
    cellGcmSetDrawArraysUnsafe(c, CELL_GCM_PRIMITIVE_LINES, 4, 40);
}

/* A switch, not a table of function pointers: the SPU image is built
 * position-independent, where a const pointer table needs run-time
 * relocations. */
static void gsw_run_case(int k, CellGcmContextData *c)
{
    switch (k) {
    case 0: gsw_case_state(c); break;
    case 1: gsw_case_flow(c); break;
    case 2: gsw_case_surface_texture(c); break;
    case 3: gsw_case_draw(c); break;
    case 4: gsw_case_consts(c); break;
    case 5: gsw_case_unsafe(c); break;
    default: break;
    }
}
static const char *const gsw_case_names[GSW_NCASES] = {
    "state", "flow", "surface-texture", "draw", "consts", "unsafe",
};

#endif
