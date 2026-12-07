/* libsha1SPURS: SHA-1 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libsha1SPURS.h>
#define PS3TC_SPURS_INST_TYPE         CellSha1SpuInstance
#define PS3TC_SPURS_STREAMS_INST_TYPE CellSha1SpuStreamsInstance
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_sha1_spu_task_elf[];

PS3TC_DEFINE_SPURS_HASH(Sha1, CellSha1SpuInstance, CellSha1SpuStreamsInstance,
                        ps3tc_sha1_spu_task_elf, "hash_sha1")
