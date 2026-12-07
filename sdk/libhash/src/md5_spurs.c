/* libmd5SPURS: MD5 message digest on SPU via SPURS Taskset2. */
#include <cell/hash/libmd5SPURS.h>
#define PS3TC_SPURS_INST_TYPE         CellMd5SpuInstance
#define PS3TC_SPURS_STREAMS_INST_TYPE CellMd5SpuStreamsInstance
#include "spurs_hash_ppu.h"

extern const unsigned char ps3tc_md5_spu_task_elf[];

PS3TC_DEFINE_SPURS_HASH(Md5, CellMd5SpuInstance, CellMd5SpuStreamsInstance,
                        ps3tc_md5_spu_task_elf, "hash_md5")
