/* libmd5SPURS: MD5 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libmd5SPURS.h>
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_md5_spu_task_elf[];

_Static_assert(sizeof(CellMd5SpuInstance) == sizeof(ps3tc_spurs_hash_inst),
               "CellMd5SpuInstance layout mismatch");

PS3TC_DEFINE_SPURS_HASH_SINGLE(Md5, CellMd5SpuInstance, ps3tc_md5_spu_task_elf, "hash_md5")
