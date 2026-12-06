/* libsha1SPURS: SHA-1 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libsha1SPURS.h>
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_sha1_spu_task_elf[];

_Static_assert(sizeof(CellSha1SpuInstance) == sizeof(ps3tc_spurs_hash_inst),
               "CellSha1SpuInstance layout mismatch");

PS3TC_DEFINE_SPURS_HASH_SINGLE(Sha1, CellSha1SpuInstance, ps3tc_sha1_spu_task_elf, "hash_sha1")
