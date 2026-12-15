/* cgCreateProgramFromFile, apart from the rest of the Cg runtime: only a
 * program that loads a container from a file has to link libfs. */
#include "cg_internal.h"

#include <malloc.h>
#include <ppu-types.h>
#include <stddef.h>

#define PSGL_CELL_FS_O_RDONLY 000000
#define PSGL_CELL_FS_SEEK_SET 0
#define PSGL_CELL_FS_SEEK_END 2

extern s32 cellFsOpen(const char *path, s32 flags, s32 *fd,
                      const void *arg, u64 argsize);
extern s32 cellFsClose(s32 fd);
extern s32 cellFsRead(s32 fd, void *ptr, u64 len, u64 *read);
extern s32 cellFsLseek(s32 fd, s64 offset, s32 whence, u64 *position);

static void *cg_read_file(const char *path, uint32_t *out_size)
{
    s32 fd = -1;
    void *data;
    u64 end = 0u;
    u64 pos = 0u;
    u64 got = 0u;

    if (out_size) *out_size = 0u;
    if (!path || !out_size) return NULL;
    if (cellFsOpen(path, PSGL_CELL_FS_O_RDONLY, &fd, NULL, 0) != 0)
        return NULL;
    if (cellFsLseek(fd, 0, PSGL_CELL_FS_SEEK_END, &end) != 0 ||
        end == 0u || end > 0xffffffffULL ||
        cellFsLseek(fd, 0, PSGL_CELL_FS_SEEK_SET, &pos) != 0) {
        cellFsClose(fd);
        return NULL;
    }

    data = malloc((size_t)end);
    if (!data) {
        cellFsClose(fd);
        return NULL;
    }
    if (cellFsRead(fd, data, end, &got) != 0 || got != end) {
        cellFsClose(fd);
        free(data);
        return NULL;
    }
    cellFsClose(fd);
    *out_size = (uint32_t)got;
    return data;
}

CG_API CGprogram CGENTRY cgCreateProgramFromFile(CGcontext ctx,
                                                 CGenum program_type,
                                                 const char *program_file,
                                                 CGprofile profile,
                                                 const char *entry,
                                                 const char **args)
{
    PSGLcgContext *context = psgl_cg_context(ctx);
    CgBinaryProgram *binary;
    uint32_t binary_size = 0u;

    (void)entry;
    (void)args;
    if (!context) {
        psgl_cg_set_error(NULL, CG_INVALID_CONTEXT_HANDLE_ERROR);
        return NULL;
    }
    if (!psgl_cg_check_program_type(context, program_type)) return NULL;
    if (!program_file) {
        psgl_cg_set_error(context, CG_INVALID_PARAMETER_ERROR);
        return NULL;
    }

    binary = (CgBinaryProgram *)cg_read_file(program_file, &binary_size);
    if (!binary) {
        psgl_cg_set_error(context, CG_FILE_READ_ERROR);
        return NULL;
    }
    return psgl_cg_create_binary_program(context, binary, binary_size, profile);
}
