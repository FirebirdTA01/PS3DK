/* libsha256SPURS: SHA-256 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libsha256SPURS.h>
#define PS3TC_SPURS_INST_TYPE         CellSha256SpuInstance
#define PS3TC_SPURS_STREAMS_INST_TYPE CellSha256SpuStreamsInstance
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_sha256_spu_task_elf[];

PS3TC_DEFINE_SPURS_HASH(Sha256, CellSha256SpuInstance, CellSha256SpuStreamsInstance,
                        ps3tc_sha256_spu_task_elf, "hash_sha256")
