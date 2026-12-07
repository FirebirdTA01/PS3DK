/* libsha224SPURS: SHA-224 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libsha224SPURS.h>
#define PS3TC_SPURS_INST_TYPE         CellSha224SpuInstance
#define PS3TC_SPURS_STREAMS_INST_TYPE CellSha224SpuStreamsInstance
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_sha224_spu_task_elf[];

PS3TC_DEFINE_SPURS_HASH(Sha224, CellSha224SpuInstance, CellSha224SpuStreamsInstance,
                        ps3tc_sha224_spu_task_elf, "hash_sha224")
