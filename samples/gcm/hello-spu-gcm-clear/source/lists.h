/* hello-spu-gcm-clear: the call lists, shared by the SPU program that builds
 * them and the PPU that checks and calls them. */
#ifndef HELLO_SPU_GCM_CLEAR_LISTS_H
#define HELLO_SPU_GCM_CLEAR_LISTS_H

#include <stdint.h>

#define LIST_COUNT       6
#define LIST_SLOT_WORDS  16      /* 64 bytes per list: a 16-byte DMA multiple */
#define LIST_MAX_WORDS   (LIST_SLOT_WORDS - 1)
#define LISTS_DONE_MAGIC 0x53504c44u   /* "SPLD" */

static const uint32_t list_colors[LIST_COUNT] = {
    0xff800000u,  /* dim red */
    0xff408000u,  /* dim green */
    0xff004080u,  /* dim blue */
    0xff808000u,  /* dim yellow */
    0xff800080u,  /* dim magenta */
    0xff008080u,  /* dim cyan */
};

/* What the SPU puts to the PPU, in RSX-visible main memory: the lists, then
 * their word counts and a completion marker.  128-byte aligned on both sides. */
typedef struct {
    uint32_t words[LIST_COUNT][LIST_SLOT_WORDS];
    uint32_t count[LIST_COUNT];
    uint32_t done;
    uint32_t pad[32 - LIST_COUNT - 1];
} spu_lists;

/* The one list both sides build: clear to `color`, then return to the
 * caller.  The SPU builds it with <cell/gcm_spu.h>, the PPU with <cell/gcm.h>
 * (to check the SPU's words). */
#define BUILD_LIST(ctx, color)                                                           \
    do {                                                                                 \
        cellGcmSetClearColor((ctx), (color));                                            \
        cellGcmSetClearSurface((ctx), CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G |              \
                                      CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_A);              \
        cellGcmSetReturnCommand(ctx);                                                    \
    } while (0)

#endif
