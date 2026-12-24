/* hello-edge-tiled - SPUs work on pictures in tiled memory of the RSX (libedgepost).
 *
 * A render target in main memory should be in a tiled region, or the RSX draws to it
 * slowly.  There the pixels have another order.  The RSX hides it, SPUs see it:
 * edgePostMakeRsxTiledImage tells the library where each tile is, and
 * edgePostDetileFBTile and edgePostTileFBTile change the order of its pixels.
 *
 * The RSX copies a picture to a tiled region, SPUs make its negative in another one,
 * and the RSX copies that back.  Then the same with only the input or the output tiled.
 * The two regions differ in pitch, bank and the place of the picture.  Every pixel must
 * be right, so the library must have the same order as the RSX, and as place() here.
 * An emulator can leave tiled memory in rows: then place() does the work of the RSX.
 * Nothing is on the screen.
 *
 * Expected: who makes the order (the RSX on a PS3), "ok" for each case and
 * "hello-edge-tiled: PASS". */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/gcm.h>
#include <edge/post/edgepost_ppu.h>
#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>

#include "../../../gcm/common/gcm_host_buffer.h"
#include "negative.h"
#include "spu_negative_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

enum { WIDTH = 1152, HEIGHT = 576, PIXELS = WIDTH * HEIGHT, REGION = 4 << 20, HOST = 16 << 20, COMMANDS = 64 << 10 };

static EdgePostWorkload workload __attribute__((aligned(128)));
static EdgePostProcessStage stage;

// A region is a multiple of 64 KB.
struct Region {
    uint8_t *memory;
    uint32_t offset, pitch, bank, x, y;     // x, y: of the picture in the region
    uint8_t *picture() const { return memory + y * pitch + x * 4; }
    uint32_t *place(uint32_t px, uint32_t py) const;
};

// The pixel of the picture at px, py in memory, with nothing from the library.  For a
// pitch that is a multiple of 512.
uint32_t *Region::place(uint32_t px, uint32_t py) const
{
    const uint32_t bx = (x + px) * 4, by = y + py;
    const auto bit = [](uint32_t v, int n) { return v >> n & 1; };
    const uint32_t column = bx / 256, row = by / 64, tile = row * (pitch / 256) + column;
    const uint32_t in_bank = (bit(column, 0) * 2 + bit(column, 1) + row + bank) % 4;
    const uint32_t inside = bx % 32 + by % 4 * 32 + (bit(bx, 6) ^ bit(by, 2)) * 128 + bit(bx, 5) * 256 +
                            (bit(bx, 6) ^ bit(by, 4) ^ bit(column, 0)) * 512 + (bit(bx, 7) ^ bit(by, 3)) * 1024 + by / 8 % 8 * 2048;
    return reinterpret_cast<uint32_t *>(memory + tile / 4 * 65536 + in_bank * 16384 + inside);
}

static int run(int spus, float *milliseconds)
{
    sys_spu_image_t image;
    sys_spu_thread_group_t group;
    int rc = sys_spu_image_import(&image, spu_negative_bin, SYS_SPU_IMAGE_PROTECT);
    if (rc != CELL_OK) return rc;
    sys_spu_thread_group_attribute_t ga = {};
    ga.nsize = 9;
    ga.name = "negative";
    rc = sys_spu_thread_group_create(&group, spus, 100, &ga);
    if (rc == CELL_OK) {
        for (int i = 0; i < spus && rc == CELL_OK; ++i) {
            sys_spu_thread_t thread;
            sys_spu_thread_attribute_t ta = { .name = "negative", .nsize = 9, .option = SPU_THREAD_ATTR_NONE };
            sys_spu_thread_argument_t arg = { uint64_t(uintptr_t(&workload)), 0, 0, 0 };
            rc = sys_spu_thread_initialize(&thread, group, i, &image, &ta, &arg);
        }
        if (rc == CELL_OK) {
            edgePostInitializeWorkload(&workload, &stage, 1);
            const uint64_t start = sys_time_get_system_time();
            rc = sys_spu_thread_group_start(group);
            if (rc == CELL_OK) {
                edgePostStallForWorkload(&workload);
                *milliseconds = float(sys_time_get_system_time() - start) / 1000;
                int cause, status;
                rc = sys_spu_thread_group_join(group, &cause, &status);
                if (rc == CELL_OK) rc = status;
            }
        }
        sys_spu_thread_group_destroy(group);
    }
    sys_spu_image_close(&image);
    return rc;
}

int main()
{
    printf("hello-edge-tiled: SPUs in tiled memory of the RSX\n");
    sys_addr_t host;
    int rc = gcm_host_buffer_alloc(HOST, &host);
    if (rc == CELL_OK) rc = cellGcmInit(COMMANDS, HOST, reinterpret_cast<void *>(uintptr_t(host)));
    const int spu = sys_spu_initialize(6, 0);
    if (rc != CELL_OK || (spu != CELL_OK && spu != int(EBUSY))) {
        printf("  memory, RSX or SPUs: %#x %#x\nhello-edge-tiled: FAIL\n", unsigned(rc), unsigned(spu));
        return 1;
    }
    CellGcmContextData *const ctx = gCellGcmCurrentContext;

    // Commands, two pictures in rows, then the regions.
    uint8_t *const base = reinterpret_cast<uint8_t *>(uintptr_t(host));
    uint32_t *const source = reinterpret_cast<uint32_t *>(base + (1 << 20)), *const result = source + PIXELS;
    uint32_t source_offset, result_offset;
    cellGcmAddressToOffset(source, &source_offset);
    cellGcmAddressToOffset(result, &result_offset);
    // 1152 pixels are no pitch of the RSX, the next one is 0x1400.  The second picture
    // starts 128 pixels and 64 rows inside its region.
    Region regions[2] = { { base + (8 << 20), 0, 0x1400, 1, 0, 0 }, { base + (12 << 20), 0, 0x1800, 2, 128, 64 } };
    for (uint32_t i = 0; i < 2; ++i) {
        Region &r = regions[i];
        cellGcmAddressToOffset(r.memory, &r.offset);
        const uint32_t size = (r.pitch * (HEIGHT + 64) + 0xffff) & ~0xffffu;
        rc = cellGcmSetTileInfo(i, CELL_GCM_LOCATION_MAIN, r.offset, size, r.pitch, CELL_GCM_COMPMODE_DISABLED, 0, r.bank);
        if (rc == CELL_OK) rc = cellGcmBindTile(i);
        if (rc != CELL_OK || size > REGION) {
            printf("  region %u: %#x\nhello-edge-tiled: FAIL\n", unsigned(i), unsigned(rc));
            return 1;
        }
    }

    static const struct { const char *name; int in, out, spus; } cases[] = {
        { "region 0 to region 1, one SPU", 0, 1, 1 },
        { "region 1 to region 0, four SPUs", 1, 0, SPUS },
        { "region 0 to itself", 0, 0, SPUS },
        { "region 1 to rows", 1, -1, SPUS },
        { "rows to region 1", -1, 1, SPUS },
    };
    uint32_t reference = 0, seed = 1;
    const auto copy = [&](uint32_t to, uint32_t to_pitch, uint32_t tx, uint32_t ty, uint32_t from, uint32_t from_pitch, uint32_t fx, uint32_t fy) {
        cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_MAIN_TO_MAIN, to, to_pitch, tx, ty, from, from_pitch, fx, fy, WIDTH, HEIGHT, 4);
        cellGcmFinish(ctx, ++reference);
    };
    const auto fill = [&] {
        for (int i = 0; i < PIXELS; ++i) {
            seed = seed * 1664525 + 1013904223;
            source[i] = seed ^ seed >> 15;
        }
    };
    const auto in_rows = [&](const Region &r) {
        int rows = 0;
        for (int y = 0; y < HEIGHT; ++y) rows += memcmp(r.picture() + y * r.pitch, source + y * WIDTH, WIDTH * 4) == 0;
        return rows;
    };
    fill();
    copy(regions[0].offset, regions[0].pitch, 0, 0, source_offset, WIDTH * 4, 0, 0);
    const bool rsx = in_rows(regions[0]) != HEIGHT;
    printf("  the order of the pixels is made by %s\n", rsx ? "the RSX" : "the PPU: this RSX copies in rows (an emulator)");

    bool ok = true;
    for (const auto &c : cases) {
        fill();
        memset(result, 0, PIXELS * 4);
        int wrong = 0, misplaced = 0;
        if (c.in >= 0) {
            const Region &r = regions[c.in];
            if (rsx) copy(r.offset, r.pitch, r.x, r.y, source_offset, WIDTH * 4, 0, 0);
            for (int i = 0; i < PIXELS; ++i) {
                uint32_t *const p = r.place(i % WIDTH, i / WIDTH);
                if (!rsx) *p = source[i];
                misplaced += *p != source[i];
            }
        }

        EdgePostImage images[3];
        const auto image = [&](EdgePostTileDir dir, int region, uint32_t *rows) {
            if (region < 0) return EdgePostImage(dir, rows, WIDTH, HEIGHT, 4);
            const Region &r = regions[region];
            EdgePostImage p = edgePostMakeRsxTiledImage(dir, r.memory, r.picture(), r.bank, WIDTH, HEIGHT);
            p.m_pitch = r.pitch;            // region 1 is wider than its picture needs
            return p;
        };
        images[0] = image(kEdgePostOutputTile, c.out, result);
        images[1] = image(kEdgePostInputTile, c.in, source);
        images[2] = EdgePostImage(WIDTH, HEIGHT, 4);
        edgePostSetupStage(&stage, images, 3, 0, 0, 0, 0, 0, 0, 0, HEAP);
        float time = 0;
        rc = stage.numTileX ? run(c.spus, &time) : -1;

        if (c.out >= 0) {
            const Region &r = regions[c.out];
            if (rsx) copy(result_offset, WIDTH * 4, 0, 0, r.offset, r.pitch, r.x, r.y);
            for (int i = 0; i < PIXELS; ++i) {
                const uint32_t v = *r.place(i % WIDTH, i / WIDTH);
                if (!rsx) result[i] = v;
                misplaced += v != (source[i] ^ 0x00ffffff);
            }
        }
        for (int i = 0; i < PIXELS; ++i) wrong += result[i] != (source[i] ^ 0x00ffffff);
        const bool good = rc == CELL_OK && !wrong && !misplaced;
        printf("  %s: %.2f ms, %d pixels wrong, %d not where place() says: %s\n", c.name, time, wrong, misplaced, good ? "ok" : "FAILED");
        if (rc != CELL_OK) printf("  SPU threads: %#x\n", unsigned(rc));
        ok = ok && good;
    }
    for (uint8_t i = 0; i < 2; ++i) cellGcmUnbindTile(i);
    printf("hello-edge-tiled: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
