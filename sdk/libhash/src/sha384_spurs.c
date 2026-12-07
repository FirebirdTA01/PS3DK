/* libsha384SPURS: SHA-384 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libsha384SPURS.h>
#define PS3TC_SPURS_INST_TYPE         CellSha384SpuInstance
#define PS3TC_SPURS_STREAMS_INST_TYPE CellSha384SpuStreamsInstance
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_sha384_spu_task_elf[];

PS3TC_DEFINE_SPURS_HASH(Sha384, CellSha384SpuInstance, CellSha384SpuStreamsInstance,
                        ps3tc_sha384_spu_task_elf, "hash_sha384")
