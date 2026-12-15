/* psglLoadShaderLibrary, apart from the rest of libPSGL: only a program that
 * loads a shader library from a file has to link libfs. */
#include <PSGL/psgl.h>

#include "psgl_context.h"
#include "ffp_emit.h"

#include <malloc.h>
#include <ppu-types.h>
#include <stddef.h>

#define PSGL_CELL_FS_O_RDONLY 000000

extern s32 cellFsOpen(const char *path, s32 flags, s32 *fd,
                      const void *arg, u64 argsize);
extern s32 cellFsClose(s32 fd);
extern s32 cellFsRead(s32 fd, void *ptr, u64 len, u64 *read);

static uint32_t psgl_read_be32(const unsigned char *data)
{
    return ((uint32_t)data[0] << 24) |
           ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) |
           (uint32_t)data[3];
}

static int psgl_bytes_equal(const unsigned char *data, const char *text,
                            uint32_t count)
{
    for (uint32_t i = 0u; i < count; i++) {
        if (data[i] != (unsigned char)text[i]) return 0;
    }
    return 1;
}

PSGL_EXPORT void psglLoadShaderLibrary(const char *filename)
{
    s32 fd = -1;
    u64 got = 0u;
    unsigned char header[16];
    uint32_t count;
    if (!filename) return;
    if (cellFsOpen(filename, PSGL_CELL_FS_O_RDONLY, &fd, NULL, 0) != 0)
        return;
    if (cellFsRead(fd, header, sizeof(header), &got) != 0 ||
        got != sizeof(header) ||
        !psgl_bytes_equal(header, "PSGLSHDR", 8u) ||
        psgl_read_be32(header + 8u) != PSGL_SHADER_LIBRARY_VERSION) {
        cellFsClose(fd);
        return;
    }

    count = psgl_read_be32(header + 12u);
    for (uint32_t i = 0u; i < count; i++) {
        unsigned char rec[12];
        uint32_t mask;
        uint32_t vp_size;
        uint32_t fp_size;
        unsigned char *vp_blob;
        unsigned char *fp_blob;
        if (cellFsRead(fd, rec, sizeof(rec), &got) != 0 ||
            got != sizeof(rec))
            break;
        mask = psgl_read_be32(rec);
        vp_size = psgl_read_be32(rec + 4u);
        fp_size = psgl_read_be32(rec + 8u);
        if (!vp_size || !fp_size || vp_size > (1024u * 1024u) ||
            fp_size > (1024u * 1024u))
            break;
        vp_blob = (unsigned char *)malloc(vp_size);
        fp_blob = (unsigned char *)malloc(fp_size);
        if (!vp_blob || !fp_blob) {
            if (vp_blob) free(vp_blob);
            if (fp_blob) free(fp_blob);
            break;
        }
        if (cellFsRead(fd, vp_blob, vp_size, &got) != 0 || got != vp_size ||
            cellFsRead(fd, fp_blob, fp_size, &got) != 0 || got != fp_size) {
            free(vp_blob);
            free(fp_blob);
            break;
        }
        if (!psgl_context_add_ffp_tex(psgl_ffp_mask_texture_units(mask),
                                      vp_blob, vp_size, fp_blob, fp_size)) {
            free(vp_blob);
            free(fp_blob);
        }
    }
    cellFsClose(fd);
    psgl_context_set_cg_dirty();
}
