/* libmstream internal core: system state, stream table, buffer cursors and the
 * callback queue.  Portable C11 (no PS3 headers) so the host tests build it
 * unchanged; the cellMS* API layer and the mixer adapters sit on top. */
#ifndef MS_CORE_H
#define MS_CORE_H
#include "ms_names.h"
#include "ms_adpcm.h"

#include <stddef.h>
#include <stdint.h>
#include "ms_dsp.h"

#define MS_MAX_STREAMS     512
#define MS_MAX_SUBS        31
#define MS_ENV_MAX_POINTS  33
#define MS_PRIORITY_BANKS  32
#define MS_PRIORITY_OFF    (-1.0f)
#define MS_ENV_NO_LOOP     0xFFu
#define MS_MAX_DSP_PAGES   7
#define MS_CHANNELS        8           /* input channels and output speakers */
#define MS_FLAG_DEBUG      1
#define MS_FLAG_ROUTABLE   2
#define MS_BUS_FLAG        0x80000     /* CELL_MS_BUS_FLAG: marks a bus number */

/* stream status bits (the values applications compare against) */
#define MS_ST_OFF          0
#define MS_ST_ON           1
#define MS_ST_PRIO_MUTE    2
#define MS_ST_PAUSE        4
#define MS_ST_PAUSE_SUB    8
#define MS_ST_PENDING      16
#define MS_ST_CLOSED       32

/* callback types */
#define MS_CB_MOREDATA     1
#define MS_CB_CLOSESTREAM  2
#define MS_CB_FINISHEDDRY  3
#define MS_CB_FINISHSTREAM 4

#define MS_STREAM_AUTOCLOSE 1

typedef void (*ms_callback_fn)(int stream, void *user, int type, void *buffer, int size);

typedef struct ms_config {
	int32_t streams, subs, dsp_pages, flags;
} ms_config;

typedef struct ms_stream {
	int32_t status;
	int32_t subbus;
	const uint8_t *buf[2];   /* [0] playing, [1] queued (0 when none) */
	uint32_t size[2];        /* bytes */
	uint32_t offset;         /* bytes consumed of buf[0] */
	uint32_t frac;           /* resampling position below one input frame (16.16), carried across periods */
	int32_t pitch, channels, initial_offset, input_type, flags;
	ms_callback_fn callback;
	void *user;
	float dry[MS_CHANNELS][MS_CHANNELS];   /* [input channel][speaker] */
	float wet[MS_CHANNELS][MS_CHANNELS];
	float wet_in_gains[MS_CHANNELS];        /* what each input channel gives to the wet path (1) */
	/* per-bus routing of this stream (index = bus number without CELL_MS_BUS_FLAG; 0 = master) */
	float route_dry[MS_MAX_SUBS + 1];
	float route_wet[MS_MAX_SUBS + 1];
	int32_t read_skip[2];                   /* Set{First,Second}ReadSkip sample skips (applied by the decoders) */
	/* volume envelope (cellMSEnvSetup); X in output frames */
	uint32_t env_x[MS_ENV_MAX_POINTS];
	float env_y[MS_ENV_MAX_POINTS];
	uint32_t env_time;                      /* output frames played since the envelope was set */
	float env_value;                        /* the last mixed block's value (GetCurrentEnv) */
	float prio_level;                       /* lower = more important; MS_PRIORITY_OFF: not ranked */
	uint32_t env_release_ms;                /* CellMSEnvelope.ReleaseRate: ms to fall by full scale */
	float env_next[4];                      /* the gains of the next period as long as nothing changes them: the old sound
	                                         * falls with them, whatever Play, cellMSEnvSetup, KEYOFF or the bypass has changed */
	float release_value;                    /* while releasing: the factor on the envelope, from 1 to 0 */
	uint8_t hist[MS_CHANNELS * 4];          /* the last consumed input frame (cubic interpolation) */
	/* CELL_MS_ADPCM (ms_adpcm.h): `offset` stays at a group of blocks, adpcm_at counts the samples used of it */
	uint32_t adpcm_hist[2][2];              /* [channel][newest first]: the decoder's values before that group */
	uint32_t adpcm_state;                   /* changes when the history is no longer the running batch's */
	uint32_t adpcm_at;
	/* Play or SetFirstRead while it plays: the old sound crosses over into the new one in the next period.  Its input is
	 * copied at the call (ms_stream_keep), because the application may take the old buffer back. */
	struct {
		uint32_t what;                      /* 0: nothing; MS_OLD_CUT and the chunks of the pool that hold the copy */
		uint32_t calls;                     /* counts such calls */
	} old;
	const float *eq_bands;                  /* cellMSCoreSetEQ: the caller's 512 band factors */
	float dry_played[MS_CHANNELS][MS_CHANNELS];   /* the last period's effective volumes outside any equaliser: 0 when silent */
	/* bytes: the streams and their effect slots share the published memory size (MS_STREAM_ROOM) */
	int8_t prio_bank;
	uint8_t info_set;         /* cellMSStreamSetInfo has been accepted */
	uint8_t late;             /* started by Play and not mixed yet: its sound comes initial_offset output samples late */
	uint8_t env_on, env_bypass, env_exp;
	uint8_t since;            /* MS_SINCE_*: calls that have come since the period took its copy of the stream (span_keep) */
	uint8_t env_points, env_loop;   /* env_loop MS_ENV_NO_LOOP: hold the last point */
	uint8_t releasing;        /* cellMSCoreStop(KEYOFF) with a release: falling */
	uint8_t fade_in;          /* silent before the next mixed period (play, resume, mute): it rises */
	uint8_t fade_out;         /* just paused: one more period sounds, fading out */
	uint8_t eq_dry, eq_wet;   /* cellMSCoreSetEQEnable */
	uint8_t dry_known;        /* dry_played is set */
	uint8_t bypass_dry, bypass_wet;
	uint8_t paused;
	uint8_t stop_pending;     /* cellMSCoreStop: finish at the next mixed period */
	uint8_t fx_on;            /* its effects run in this period */
	uint8_t fx_alive;         /* they asked to go on */
	uint8_t fx_told;          /* FINISHEDDRY has been raised */
	uint8_t fx_ran;           /* they have run in this period */
	int32_t fx_tail;          /* 0, or its data has ended and its effects go on: the state they get next */
} ms_stream;

/* The pool of the old sounds: 31 chunks, one for each bit of `what` but the last.  Calls may come from another thread
 * than the mixer's, so chunks are taken and given back in one step each, and `what` changes hands in one step as well:
 * who takes it out of the stream owns the chunks, and nobody else reads or writes them or gives them back. */
#define MS_OLD_CUT    0x80000000u   /* the sound changes; without a chunk (none free, or it is too long) the old one is cut */
#define MS_OLD_CHUNKS 31u
#define MS_OLD_CHUNK  1088u         /* the head and one channel of 16 bits at 48000 Hz */
#define MS_OLD_BYTES  (MS_OLD_CHUNKS * MS_OLD_CHUNK)
typedef struct ms_old {              /* the head: complete before `what` is published, not changed after */
	uint32_t state;                  /* the stream's adpcm_state: another one is another stream, or another start */
	uint32_t frames, phase, step;    /* as in ms_voice */
	uint32_t groups;                 /* CELL_MS_ADPCM */
	uint32_t bytes;                  /* of what follows */
	int32_t channels, input_type;
	float gain[4];                   /* its envelope in the period in which it falls, for each MS_ENV_BLOCK */
} ms_old;
/* What the planner has taken for the stream whose period it plans, for all batches of that period. */
typedef struct ms_old_plan {
	int stream;                      /* -1: none */
	uint32_t what, calls, state;     /* the stream's, when its period began */
} ms_old_plan;

/* One bus-to-bus route on one path (dry or wet). */
typedef struct ms_route {
	int32_t on;
	float volume;
} ms_route;

#define MS_PATH_DRY 0
#define MS_PATH_WET 1
/* route modes (CELL_MS_ROUTES values) */
#define MS_ROUTE_OFF         0
#define MS_ROUTE_ON          1
#define MS_ROUTE_ALL_OFF     2
#define MS_ROUTE_VOLUME_ONLY 3

/* The pending callback of a stream.  Measured: there is one, the newest; MOREDATA that nobody
 * collected gives way to what comes after it, and opening the stream again drops it.  So the end
 * of a stream cannot be lost.  The handler is captured when the event is raised (fn 0: no stream
 * callback was set; the global one is used at delivery).  The mixer and the thread that delivers
 * never wait for each other: `seq` is odd while the mixer writes. */
typedef struct ms_event {
	const void *buffer;
	ms_callback_fn fn;
	void *user;
	int32_t size, type;
	uint32_t seq, read;       /* pending while they differ */
} ms_event;

#define MS_SLOT_BYPASS 1
#define MS_SLOT_START  2   /* call the effect's init before it runs next */

/* One effect slot of a stream or a bus.  The parameters belong to the application and the
 * effect; the library's own two values use the rest of the 256 bytes. */
typedef struct ms_slot {
	uint8_t param[MS_DSP_PARAM_BYTES];
	int32_t handle;           /* MS_DSP_OFF: empty.  Any number is kept, loaded or not (measured) */
	int32_t flags;            /* MS_SLOT_* */
} ms_slot;
_Static_assert(sizeof(ms_slot) == MS_DSP_PARAM_STRIDE, "ms_slot: one parameter block");

/* What a stream may take in all: the published size grows by 3530 bytes a stream, and 512 of them
 * share what its constant part has left beside the blocks for effects. */
#define MS_STREAM_ROOM     3688u
_Static_assert(sizeof(ms_stream) + sizeof(ms_event) + 1u + MS_DSP_SLOTS * sizeof(ms_slot) <= MS_STREAM_ROOM, "512 streams fit the published size");

typedef struct ms_system {
	uint32_t magic;
	ms_config config;
	ms_stream *streams;       /* config.streams entries, inside the caller's memory */
	ms_event *events;         /* one for each stream */
	int32_t last_error;
	int32_t paused;
	ms_callback_fn global_callback;
	void *global_user;
	void *memory;             /* the caller's block (returned by close) */
	ms_route *routes;         /* [src bus][dst bus][path]: buses 0 (master) .. config.subs */
	uint8_t *needed;          /* one byte per stream: 1 while it has undelivered callbacks */
	volatile int32_t needed_held;   /* set by GetCallbacksNeeded, cleared by Free; the mixer waits on it */
	/* bus volume matrices [path][bus][input channel][speaker], bus 0 = master: 0 until set,
	 * so a bus passes nothing until the application gives it a volume (measured) */
	float bus_vol[2][MS_MAX_SUBS + 1][MS_CHANNELS][MS_CHANNELS];
	float bus_wet_in_gain[MS_MAX_SUBS + 1];
	/* bus equalisers: the caller's 512 band factors and the switches */
	const float *bus_eq_bands[MS_MAX_SUBS + 1];
	uint8_t bus_eq_dry[MS_MAX_SUBS + 1], bus_eq_wet[MS_MAX_SUBS + 1];
	/* effects: MS_DSP_SLOTS slots for each stream, then for each bus (master first) */
	ms_slot *slots;
	char (*masks)[2][MS_CHANNELS];      /* [bus * MS_DSP_SLOTS + slot][in, out][call]: channel bits */
	uint32_t time_buses;                /* bit n: bus n runs effects on samples, else on frequencies */
	ms_dsp_pages dsp;
	int32_t fx_ready;                   /* a worker with effects runs (set by the scheduler) */
	uint32_t fx_alive;                  /* the answers of the batch just rendered (set by the renderer) */
	uint32_t fx_buses;                  /* bit n: in this period bus n has an effect to run */
	volatile int32_t fx_busy;           /* a batch is with the worker, which may be fetching a page of effects */
	/* What holds for the whole period: the lock is free between two batches, and what other threads change then is for
	 * the next period.  Taken by ms_period_begin. */
	struct {
		int32_t paused;
		uint32_t time_buses;            /* as above */
		uint32_t eq_wet;                /* bit n: the wet path of bus n goes through its equaliser */
		float wet_in_gain[MS_MAX_SUBS + 1];
	} now;
	uint8_t *fx_blocks;                 /* MS_FX_BLOCK_BYTES for the output and each bus; 0 without pages */
	uint8_t *bus_bands;                 /* MS_FX_BANDS_BYTES for each bus: the factors of this period, copied for those that are on */
	/* priority banks: threshold (MAX_THRESHOLD) and stream limit (512) by default */
	float bank_threshold[MS_PRIORITY_BANKS];
	int32_t bank_limit[MS_PRIORITY_BANKS];
} ms_system;

/* Bytes the caller must provide for `c`: the platform's published sizing (so
 * code written for it allocates enough).  Returns -1 and sets *why to the field
 * that is out of range (the API layer reports it and stops). */
int32_t ms_needed_size(const ms_config *c, const char **why);

/* The first slot of a stream or of a bus, valid numbers only. */
static inline ms_slot *ms_stream_slots(const ms_system *sys, int s) { return sys->slots + (size_t)s * MS_DSP_SLOTS; }
static inline ms_slot *ms_bus_slots(const ms_system *sys, int b) { return ms_stream_slots(sys, sys->config.streams + b); }

/* Lay the system out in `memory` (size from ms_needed_size).  0, or -1 when the
 * layout would not fit (a build-time bug; the host test proves it never does). */
int ms_system_init(ms_system *sys, void *memory, const ms_config *c);

/* A CELL_MS_ADPCM stream begins anew at a block: no history, and what a running batch brings back is dropped. */
void ms_adpcm_reset(ms_stream *st);
/* Such a stream moves on by `frames`: like ms_stream_consume, or, without `turns`, no further than the end of the
 * playing buffer and without a callback.  Returns the groups of blocks that are used up. */
uint32_t ms_adpcm_consume(ms_system *sys, int s, uint32_t frames, int turns);
/* The samples of the group of blocks at `at` of a buffer of `size` bytes, 0 at its end.  A buffer below one block
 * has none (measured). */
static inline uint32_t ms_adpcm_group(uint32_t size, uint32_t at)
{
	return size < MS_ADPCM_BLOCK || at >= size ? 0 : ms_adpcm_samples(size - at);
}

/* streams: lowest free number, or -1 when none is free */
int ms_stream_open(ms_system *sys);
/* Routing of a stream after SetInfo: gain 1 (dry and wet) on its own bus, nothing else. */
void ms_stream_route_reset(ms_stream *st, int32_t subbus_group, int32_t subs);

/* The envelope's gain `time` output frames after it was set (measured: linear,
 * or y0 + (y1 - y0) * p^2 for EXP, between points; before the first point its
 * Y; after the last its Y, or time wrapped to the loop point). */
float ms_env_value(const ms_stream *st, uint32_t time);

/* Rank every priority bank and set or clear MS_ST_PRIO_MUTE on its streams
 * (measured): a bank with no more playing ranked streams than its limit mutes
 * none; otherwise only streams with level <= threshold are eligible and the
 * `limit` lowest levels play (ties: the lower stream number).  Paused streams
 * keep their place; MS_PRIORITY_OFF streams are never ranked or muted. */
void ms_priority_update(ms_system *sys);

/* What one unit on an input channel of a bus becomes at the output, for this period:
 * m[channel][speaker].  Each bus adds two ways through it (measured): the dry one, its dry
 * volume matrix times the dry route, and the wet one, its wet input gain times its wet volume
 * matrix times the wet route; master has no route.  The band factors of all equalisers on the
 * way multiply (measured), so what passes different equalisers is kept apart: `eq` has bit b
 * set for the equaliser of bus b, which a bus may use on either way or both. */
typedef struct ms_path {
	int32_t bus;
	int32_t time;        /* the bus works on samples: no equaliser of a stream acts on the way into it (measured) */
	uint32_t eq;
	int32_t target;      /* MS_TARGET_OUTPUT, or the bus with effects where this way ends */
	int32_t way;         /* only for what leaves a bus with effects: MS_PATH_DRY or _WET */
	float m[MS_CHANNELS][MS_CHANNELS];
} ms_path;

/* One for each bus, and more when a bus reaches the output through different sets of
 * equalisers.  When they run out, a further set of a bus uses the equalisers of its first. */
#define MS_MAX_PATHS 64

int ms_bus_paths(const ms_system *sys, ms_path *paths);   /* fills paths[MS_MAX_PATHS], returns the count */

/* With effects on the buses sys->fx_buses: for a stream such a bus is where the way ends.  What
 * leaves these buses goes to `outs` (its two ways apart; the wet input gain is not in it, nor the
 * bus's own equaliser on the wet way, because both act before the effects), and `order` gets the
 * buses, one that feeds another first. */
#define MS_MAX_FX_PATHS 128
int ms_bus_paths_fx(const ms_system *sys, ms_path *paths, ms_path *outs, int *out_count, uint8_t *order, int *order_count);

/* What keeps one part of a stream apart from another: the equalisers it passes (the buses' bits,
 * and its own) and, above them, its target. */
#define MS_EQ_OWN    (INT64_C(1) << 32)
#define MS_SET(target, eq) ((int64_t)(target) << 33 | (int64_t)(eq))
#define MS_SET_TARGET(set) ((int)((set) >> 33))
#define MS_SET_EQS(set)    ((uint32_t)(set))

/* The smallest set above `after` that a part of the stream has, or -1.  The wet way of a stream whose
 * effects run is not counted, here and below: it starts at the effects. */
int64_t ms_stream_next_eq(const ms_stream *st, const ms_path *paths, int count, int64_t after);

/* The part of a stream that passes exactly the equalisers `eq`, as one [input channel][speaker]
 * matrix.  It too has a dry way, its volume matrix, and a wet one, which is mono (measured): its
 * channels, each times its wet input gain, are added and take the wet volumes of channel 0.
 * Both are multiplied with the route gains and the matrices of the buses.  Returns 0, with `out`
 * all 0, when no part does. */
int ms_stream_effective(const ms_stream *st, const ms_path *paths, int count, int64_t eq,
                        float out[MS_CHANNELS][MS_CHANNELS]);
int ms_stream_close(ms_system *sys, int s);
int ms_stream_status(const ms_system *sys, int s);
int ms_stream_play(ms_system *sys, int s);
/* The pool (see MS_OLD_CUT): takes room for `bytes`, 0 when there is none; the place of what was taken; gives it back. */
uint32_t ms_old_take(uint32_t bytes);
uint8_t *ms_old_at(uint32_t what);
void ms_old_give(uint32_t what);
extern ms_old_plan ms_old_planned;
uint32_t ms_old_free(void);   /* the chunks nobody has, for the tests */
void ms_stream_counts(const ms_system *sys, int *free_streams, int *used_streams);

enum { MS_SINCE_PLAY = 1, MS_SINCE_ENV = 2, MS_SINCE_DATA = 4 };   /* Play; cellMSEnvSetup; a new first or second buffer */

/* The place where Play begins: the start of the playing buffer, after initialOffset samples. */
void ms_stream_restart(ms_stream *st);

/* The stream has a buffer to go on with after the playing one. */
static inline int ms_stream_queued(const ms_stream *st) { return st->buf[1] && st->size[1]; }

/* The stream stops, at its end or on request (measured): FINISHSTREAM and off, or CLOSESTREAM and
 * closed for an AUTOCLOSE stream, with the buffer that is queued and its size (0 without one). */
void ms_stream_finish(ms_system *sys, int s);

/* Consume `bytes` of stream `s`'s input (the mixer reports what it read).  When the playing
 * buffer ends: queue MOREDATA (the finished buffer, its size) and change places with the queued
 * one, or finish the stream when there is none.  Returns the bytes actually consumed. */
uint32_t ms_stream_consume(ms_system *sys, int s, uint32_t bytes);

/* The mixer has rendered stream `s` once: PENDING clears. */
void ms_stream_mixed(ms_system *sys, int s);

/* Callbacks: raised by the mixer, replacing the stream's pending one, and run on the application's thread. */
void ms_event_push(ms_system *sys, int stream, int type, const void *buffer, int size);
int ms_events_deliver(ms_system *sys);   /* runs the callbacks; returns how many */

/* Bus routing.  Buses are 0 (master) .. config.subs; a bus value may carry the
 * bus flag.  `path` is 0 dry, 1 wet, 2 both.  Returns 0, or a negative code:
 * -1 invalid bus, -2 circular (a bus to itself, master as a source, or a cycle). */
#define MS_ROUTE_ERR_INVAL    (-1)
#define MS_ROUTE_ERR_CIRCULAR (-2)
int ms_route_set(ms_system *sys, int src, int dst, int path, int mode, float dry_volume, float wet_volume);
int ms_route_get(const ms_system *sys, int src, int dst, int *dry_on, int *wet_on, float *dry_volume, float *wet_volume);

#endif
