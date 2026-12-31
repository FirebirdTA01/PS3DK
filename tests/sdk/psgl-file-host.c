/* Exercise the two readers with controlled file sizes and short reads.
 * No large allocation or real file is needed for the size limit. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cg_internal.h"

#define __SYS_FILE_H__
#define SYS_O_RDONLY 0
typedef int32_t s32;
typedef uint64_t u64;
static u64 length, offset;
static int short_read, reads, seeks, closed, added;
static const unsigned char library[] = {
    'P','S','G','L','S','H','D','R', 0,0,0,1, 0,0,0,1,
    0,0,0,1, 0,0,0,1, 0,0,0,1, 42, 43
};
static s32 sysLv2FsOpen(const char *path, s32 flags, s32 *fd, uint32_t mode,
                       const void *arg, u64 size)
{
    assert(flags == SYS_O_RDONLY && !mode && !arg && !size);
    reads = seeks = closed = added = 0;
    offset = 0;
    *fd = 7;
    return strcmp(path, "missing") == 0 ? -1 : 0;
}
static s32 sysLv2FsLSeek64(s32 fd, u64 pos, s32 origin, u64 *out)
{
    assert(fd == 7 && pos == 0 && origin == (seeks ? SEEK_SET : SEEK_END));
    ++seeks;
    *out = offset = origin == SEEK_END ? length : 0;
    return 0;
}
static s32 sysLv2FsRead(s32 fd, void *data, u64 n, u64 *got)
{
    assert(fd == 7 && n && offset + n <= sizeof library);
    *got = ++reads == short_read ? n - 1 : n;
    memcpy(data, library + offset, *got);
    offset += *got;
    return 0;
}
static s32 sysLv2FsClose(s32 fd)
{
    assert(fd == 7 && !closed);
    closed = 1;
    return 0;
}

static PSGLcgContext ctx;
static CGerror error;
PSGLcgContext *psgl_cg_context(CGcontext c) { return c; }
int psgl_cg_check_program_type(PSGLcgContext *c, CGenum type)
{
    return c == &ctx && type == CG_BINARY;
}
void psgl_cg_set_error(PSGLcgContext *c, CGerror e) { assert(c == &ctx); error = e; }
CGprogram psgl_cg_create_binary_program(PSGLcgContext *c, CgBinaryProgram *data,
                                        uint32_t size, CGprofile profile)
{
    (void)profile;
    assert(c == &ctx && size == sizeof library && !memcmp(data, library, size));
    free(data);
    return (CGprogram)&ctx;
}

#define PS3DK_PSGL_H
#define PSGL_EXPORT
#define PS3DK_LIBPSGL_CONTEXT_H
uint32_t psgl_ffp_mask_texture_units(uint32_t mask) { return mask; }
static int psgl_context_add_ffp_tex(uint32_t units, unsigned char *vp, uint32_t vs,
                                    unsigned char *fp, uint32_t fs)
{
    assert(units == 1 && vs == 1 && fs == 1 && *vp == 42 && *fp == 43);
    ++added;
    return 0; /* let the caller free the pair */
}
static void psgl_context_set_cg_dirty(void) {}

#include "cg_program_file.c"
#include "psgl_shader_library.c"

static void binary(const char *name, u64 size, int cut, int succeeds)
{
    length = size;
    short_read = cut;
    error = CG_NO_ERROR;
    CGprogram p = cgCreateProgramFromFile(&ctx, CG_BINARY, name, CG_PROFILE_SCE_VP_RSX, NULL, NULL);
    assert((p != NULL) == succeeds);
    assert(error == (succeeds ? CG_NO_ERROR : CG_FILE_READ_ERROR));
    assert(closed == (strcmp(name, "missing") != 0));
    assert(reads == (size == sizeof library));
    assert(seeks == closed + reads);  /* no rewind for an unacceptable size */
}
int main(void)
{
    binary("missing", 0, 0, 0);
    binary("empty", 0, 0, 0);
    binary("limit", 1ULL << 32, 0, 0);
    binary("large", (1ULL << 32) + 1, 0, 0);
    binary("short", sizeof library, 1, 0);
    binary("whole", sizeof library, 0, 1);
    for (short_read = 0; short_read <= 4; ++short_read) {
        psglLoadShaderLibrary("library");
        assert(closed && added == !short_read);
        assert(reads == (short_read ? short_read : 4));
    }
    puts("PASS: file sizes and short reads");
}
