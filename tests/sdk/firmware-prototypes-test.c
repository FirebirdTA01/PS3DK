/* Declarations of firmware functions pinned parameter by parameter.
 *
 * A wrong parameter list compiles and links, and the firmware then reads
 * whatever is in the registers.  Each PIN fails to compile when the header's
 * declaration differs from the one given here.  Add a row when a declaration
 * is corrected or when a new firmware library is declared.
 * Run by tests/sdk/firmware-prototypes-test.sh.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <cell/codec/libatrac3multi.h>
#include <cell/spurs.h>
#include <cell/vpost.h>
#include <np.h>
#include <sysutil/sysutil_music.h>
#include <sysutil/sysutil_music2.h>

#define PIN(name, ret, ...) \
    _Static_assert(__builtin_types_compatible_p(__typeof__(&name), ret (*)(__VA_ARGS__)), \
                   #name ": the header declares other parameters")

PIN(cellVpostExec, int32_t, CellVpostHandle, const void *, const CellVpostCtrlParam *,
    void *, CellVpostPictureInfo *);

PIN(cellAtracMultiSetDataAndGetMemSize, int32_t, CellAtracMultiHandle *, uint8_t *,
    uint32_t, uint32_t, uint32_t, int32_t *, uint32_t *);
PIN(cellAtracMultiResetPlayPosition, int32_t, CellAtracMultiHandle *, uint32_t,
    uint32_t, int32_t *);
PIN(cellAtracMultiGetTrackArray, int32_t, CellAtracMultiHandle *, int32_t *);

PIN(cellMusicInitialize, int, int, sys_memory_container_t, int, CellMusicCallback, void *);
PIN(cellMusicInitialize2, int, int, int, CellMusic2Callback, void *);
PIN(cellMusicInitialize2SystemWorkload, int, int, CellMusic2Callback, void *, CellSpurs *,
    const uint8_t *, const CellSpursSystemWorkloadAttribute *);
PIN(cellMusicSetSelectionContext2, int, CellMusicSelectionContext *);
PIN(cellMusicGetSelectionContext2, int, CellMusicSelectionContext *);

PIN(sceNpClansInit, int, const SceNpCommunicationId *, const SceNpCommunicationPassphrase *,
    void *, size_t, uint32_t);
PIN(sceNpUtilGetPlatformType, SceNpPlatformType, const SceNpId *);
PIN(sceNpUtilSetPlatformType, int, SceNpId *, SceNpPlatformType);

#ifdef SELF_CHECK   /* must not compile: one parameter short */
PIN(cellAtracMultiGetTrackArray, int32_t, CellAtracMultiHandle *);
#endif
