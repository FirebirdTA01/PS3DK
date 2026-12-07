/*
 * Shared PPU <-> SPU wire protocol for the SPURS hash task libraries
 * (single-task and concurrent multi-stream modes across all 6 algorithms).
 *
 * All fields are fixed-width so PPU ILP32, PPU LP64, SPU, and host tests
 * agree on layout and sizes.
 */

#ifndef PS3TC_LIBHASH_SPURS_PROTO_H
#define PS3TC_LIBHASH_SPURS_PROTO_H

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define PS3TC_HASH_ALIGNED(n) __attribute__((aligned(n)))
#elif defined(_MSC_VER)
#define PS3TC_HASH_ALIGNED(n) __declspec(align(n))
#else
#define PS3TC_HASH_ALIGNED(n)
#endif

#define PS3TC_HASH_SPU_DEFAULT_DMA_SIZE 2048u
#define PS3TC_HASH_SPU_STREAM_DMA_SIZE  4096u
#define PS3TC_HASH_SPU_MAX_DMA_SIZE     16384u

#define PS3TC_HASH_SPU_MAX_STREAMS      64u
#define PS3TC_HASH_SPU_STREAMS_PER_TASK 4u
#define PS3TC_HASH_SPU_MAX_TASKS        16u
#define PS3TC_HASH_SPU_STREAM_Q_DEPTH   32u

enum {
	PS3TC_HASH_CMD_PROCESS       = 1,
	PS3TC_HASH_CMD_FINISH        = 2,
	PS3TC_HASH_CMD_FINISH_STREAM = 3,
	PS3TC_HASH_CMD_TERMINATE     = 4
};

enum {
	PS3TC_HASH_SPU_MODE_SINGLE   = 0,
	PS3TC_HASH_SPU_MODE_STREAM   = 1
};

enum {
	PS3TC_HASH_SPU_FLAG_ACTIVE      = 1u << 0,
	PS3TC_HASH_SPU_FLAG_OWN_QUEUE   = 1u << 1,
	PS3TC_HASH_SPU_FLAG_OWN_EVENT   = 1u << 2,
	PS3TC_HASH_SPU_FLAG_ENDING      = 1u << 3,
	PS3TC_HASH_SPU_FLAG_JOINED      = 1u << 4,
	PS3TC_HASH_SPU_FLAG_Q_ATTACHED  = 1u << 5,
	PS3TC_HASH_SPU_FLAG_EV_ATTACHED = 1u << 6,
	PS3TC_HASH_SPU_FLAG_CLEANUP     = 1u << 7
};

/* Per-stream SPU-written, PPU-read completion state (128 bytes = 1 cache line
 * per stream so concurrent streams never share a cache line).
 * bit_seq[b] increments whenever the SPU completes a ProcessStreamData chunk
 * carrying flag bit (1u << b); done_seq stores the sequence token of the most
 * recently completed GetStreamResult digest DMA. */
typedef struct PS3TC_HASH_ALIGNED(128) ps3tc_hash_stream_slot {
	uint32_t bit_seq[16];
	uint32_t done_seq;
	uint32_t reserved[15];
} ps3tc_hash_stream_slot;

/* Startup configuration passed by EA in CellSpursTaskArgument.u64[0].
 * 128 bytes, cache-line aligned for a single MFC DMA transfer. */
typedef struct PS3TC_HASH_ALIGNED(128) ps3tc_hash_spu_cfg {
	uint64_t ea_queue;
	uint64_t ea_event;
	uint64_t ea_stream_slots;
	uint32_t dma_buf_size;
	uint16_t wake_bit_base;
	uint8_t  num_lanes;
	uint8_t  mode;
	uint8_t  reserved[96];
} ps3tc_hash_spu_cfg;

/* 16-byte SPURS queue entry (minimum SPURS queue entry size). */
typedef struct PS3TC_HASH_ALIGNED(16) ps3tc_hash_cmd {
	uint64_t ea;
	uint32_t size;
	uint16_t flag;
	uint8_t  cmd;
	uint8_t  lane;
} ps3tc_hash_cmd;

#endif /* PS3TC_LIBHASH_SPURS_PROTO_H */
