/* libsha512SPURS: SHA-512 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libsha512SPURS.h>
#define PS3TC_SPURS_INST_TYPE         CellSha512SpuInstance
#define PS3TC_SPURS_STREAMS_INST_TYPE CellSha512SpuStreamsInstance
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_sha512_spu_task_elf[];

PS3TC_DEFINE_SPURS_HASH(Sha512, CellSha512SpuInstance, CellSha512SpuStreamsInstance,
                        ps3tc_sha512_spu_task_elf, "hash_sha512")
