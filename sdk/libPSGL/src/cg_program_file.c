/* Keep the file loader in its own archive member. Use LV2 directly so
 * callers need no filesystem import archive. */
#include "cg_internal.h"

#include <malloc.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/file.h>

static void *cg_read_file(const char *path, uint32_t *out_size)
{
    s32 fd = -1;
    void *data;
    u64 end = 0u;
    u64 pos = 0u;
    u64 got = 0u;

    if (out_size) *out_size = 0u;
    if (!path || !out_size) return NULL;
    if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0)
        return NULL;
    if (sysLv2FsLSeek64(fd, 0, SEEK_END, &end) != 0 ||
        end == 0u || end > 0xffffffffULL ||
        sysLv2FsLSeek64(fd, 0, SEEK_SET, &pos) != 0) {
        sysLv2FsClose(fd);
        return NULL;
    }

    data = malloc((size_t)end);
    if (!data) {
        sysLv2FsClose(fd);
        return NULL;
    }
    if (sysLv2FsRead(fd, data, end, &got) != 0 || got != end) {
        sysLv2FsClose(fd);
        free(data);
        return NULL;
    }
    sysLv2FsClose(fd);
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
