/* libmstream: the ready-made effects, shared by the calls that set them up (ms_fxlib_api.c, PPU)
 * and by the SPU programs (effects/).  The layouts are this library's own. */
#ifndef MS_FXLIB_H
#define MS_FXLIB_H

#include <stdint.h>

#define MS_FX_CHANNELS   8
#define MS_FX_RATE       48000

/* A two-pole filter as two integrators.  They hold the parts of the input that would leave them as they are: a
 * steady `b`, and a `c` that changes its sign with every sample.  These two parts have their own gains, `low` at
 * 0 Hz and `high` at half the rate, and only the rest is filtered:
 *   d = x - b - c, y = first d + low b + high c, then b = b + deep d, c = -(c + wide d).
 * With g the tangent of the corner and k the loss: wide = 2 / (1 + g (g + k)), deep = g g wide.  Without input
 * b^2 + (g c)^2 never grows; so the factors may change at any block, if c is changed to keep g c.  A filter that
 * keeps its last outputs instead can grow without end when they do.  A small gain at one end must not be the
 * difference of large factors: a shelf of 200 dB has 1 at one end and 1e10 at the other. */
typedef struct ms_fx_factors {
	float wide, deep, first, low, high;
	float g, per_g;                    /* and 1 / g */
	uint32_t on;                       /* 0: the sound passes unchanged */
} ms_fx_factors;

typedef struct ms_fx_past { float c, b, g, rest; } ms_fx_past;       /* with the g that c belongs to */

/* Filter: the application's memory holds one of these for each channel. */
typedef struct ms_fx_filter_channel {
	ms_fx_factors factors;             /* written by the PPU */
	ms_fx_past past;                   /* written by the SPU */
} ms_fx_filter_channel;
typedef struct ms_fx_filter_param {
	uint32_t memory;                   /* ms_fx_filter_channel[MS_FX_CHANNELS] */
	uint8_t mode[MS_FX_CHANNELS];
	float setting[MS_FX_CHANNELS][3];  /* frequency, resonance, gain, for cellMSFXFilterGet */
} ms_fx_filter_param;
#define MS_FX_FILTER_BYTES 384

/* Delay: for each channel a head and a line of one second. */
#define MS_FX_TAPS       4
#define MS_FX_LINE       48000         /* samples */
#define MS_FX_DELAY_MIN  256           /* samples; the shortest delay the SPU program can do */
typedef struct ms_fx_delay_set {       /* written by the PPU */
	ms_fx_factors in[2], tap[MS_FX_TAPS];
	uint32_t samples[MS_FX_TAPS];      /* a multiple of 4 */
	float volume[MS_FX_TAPS], feedback[MS_FX_TAPS];
	float dry, input, pad[2];
} ms_fx_delay_set;
typedef struct ms_fx_delay_past {      /* written by the SPU */
	ms_fx_past in[2], tap[MS_FX_TAPS];
	uint32_t at, pad[3];               /* where the next sample goes in the line */
} ms_fx_delay_past;
typedef struct ms_fx_delay_head {
	ms_fx_delay_set set;
	ms_fx_delay_past past;
	uint32_t channels;                 /* in the first head: how many there are */
	uint8_t spare[588];
} ms_fx_delay_head;
typedef struct ms_fx_delay_param {
	uint32_t memory;                   /* ms_fx_delay_head[channels], then the lines */
	uint32_t channels;
} ms_fx_delay_param;
#define MS_FX_DELAY_BYTES 192960       /* for each channel */

/* Reverb.  A channel's memory: the head, what the all-passes keep, the past of the filtered input, eight lines.
 * Reflections and lines are longer than a block, so that a block never needs what it makes itself.  The line
 * lengths are no multiples of 4: lines that all are would let only every fourth sample sound. */
#define MS_FX_REVERB_BYTES    108160   /* for each channel (measured) */
#define MS_FX_REVERB_LINES    8
#define MS_FX_REVERB_TAPS     7
#define MS_FX_REVERB_LENGTHS  { 1031, 1171, 1361, 1531, 1697, 1867, 2039, 2221 }
#define MS_FX_REVERB_LINE(n)  (((n) + 3) & ~3)         /* samples of memory for a line */
#define MS_FX_REVERB_ALL      12932    /* samples of all lines */
#define MS_FX_REVERB_PASS0    68       /* the all-passes, samples, multiples of 4 */
#define MS_FX_REVERB_PASS1    124
#define MS_FX_REVERB_PASS2    188
#define MS_FX_REVERB_PASSES   (MS_FX_REVERB_PASS0 + MS_FX_REVERB_PASS1 + MS_FX_REVERB_PASS2)
#define MS_FX_REVERB_PRE      7104     /* the longest pre-delay, samples: 148 ms */
#define MS_FX_REVERB_FEEDS    3        /* the tail is fed three times, so that it swells instead of starting at once */
#define MS_FX_REVERB_READS    (MS_FX_REVERB_TAPS + MS_FX_REVERB_FEEDS)
#define MS_FX_REVERB_PAST     12224    /* samples of input that are kept */
typedef struct ms_fx_reverb_set {      /* written by the PPU */
	ms_fx_factors in[2];               /* low-pass, high-pass */
	float line[MS_FX_REVERB_LINES];    /* what is left after one turn */
	float tap[MS_FX_REVERB_READS];     /* the reflections, then what goes into the tail */
	uint32_t tap_at[MS_FX_REVERB_READS];   /* samples ago */
	float dry, late, pole, pad;
} ms_fx_reverb_set;
typedef struct ms_fx_reverb_past {     /* written by the SPU */
	ms_fx_past in[2];
	float low[MS_FX_REVERB_LINES];
	uint32_t line_at[MS_FX_REVERB_LINES];  /* where the next sample goes */
	uint32_t at, pad[3];
} ms_fx_reverb_past;
typedef struct ms_fx_reverb_head {
	ms_fx_reverb_set set;
	ms_fx_reverb_past past;
	uint32_t channels;                 /* of the whole memory, in the first head */
	uint32_t pad[47];
} ms_fx_reverb_head;
typedef struct ms_fx_reverb_param { uint32_t memory, channels; } ms_fx_reverb_param;
_Static_assert(sizeof(ms_fx_reverb_set) == 192 && sizeof(ms_fx_reverb_past) == 112 && sizeof(ms_fx_reverb_head) == 496, "reverb head");
_Static_assert(sizeof(ms_fx_reverb_head) + 4 * (MS_FX_REVERB_PASSES + MS_FX_REVERB_PAST + MS_FX_REVERB_ALL) <= MS_FX_REVERB_BYTES, "reverb memory");

/* Parametric equaliser: four filters in a row for each channel. */
#define MS_FX_PARA_EQ_FILTERS 4
typedef struct ms_fx_para_eq_channel { ms_fx_filter_channel filter[MS_FX_PARA_EQ_FILTERS]; } ms_fx_para_eq_channel;
typedef struct ms_fx_para_eq_param {
	uint32_t memory;                   /* ms_fx_para_eq_channel[channels] */
	uint32_t channels;
} ms_fx_para_eq_param;
#define MS_FX_PARA_EQ_PAIR_BYTES 384   /* for each two channels, also begun ones (measured) */

/* Graphic equaliser: a table of gains for each channel, 16-byte aligned. */
#define MS_FX_BANDS      512
typedef struct ms_fx_eq_param { uint32_t table[MS_FX_CHANNELS]; } ms_fx_eq_param;

/* Meter: the application's records (CellMSFXMeter). */
typedef struct ms_fx_meter_record {
	float threshold;                   /* written by the application, the rest by the SPU */
	float peak, rms;
	int32_t over;
	float average, max_peak, max_rms;
	int32_t max_over;
} ms_fx_meter_record;
typedef struct ms_fx_meter_param { uint32_t records, channels; } ms_fx_meter_param;

typedef struct ms_fx_distortion_param { float a, b, limit, gate, wet, dry; } ms_fx_distortion_param;
typedef struct ms_fx_softclip_param { float drive, gain; } ms_fx_softclip_param;     /* [MS_FX_CHANNELS] */
typedef struct ms_fx_ringmod_param { float hz, amplitude; } ms_fx_ringmod_param;      /* [MS_FX_CHANNELS] */

/* The application's record (CellMSFXCompressorInfo). */
typedef struct ms_fx_compressor_record {
	float power;                       /* written by the SPU */
	int32_t first_band, last_band;
	float ratio, threshold, attack, release, makeup_gain;
	float current, mult_by;            /* written by the SPU */
	float soft_knee;
	int32_t flags;
} ms_fx_compressor_record;
typedef struct ms_fx_compressor_param { uint32_t record, calc; } ms_fx_compressor_param;
typedef struct ms_fx_multi_param {
	uint32_t records, calc, channels;  /* ms_fx_compressor_record[], at least channels */
	uint8_t inputs[MS_FX_CHANNELS];    /* for each channel that is changed: the channels it listens to */
} ms_fx_multi_param;
#define MS_FX_COMPRESSOR_PEAK 1        /* flags of the record: CELL_MSFX_COMPRESSOR_PEAK_MODE, ... */
#define MS_FX_COMPRESSOR_MAX  2        /* ... _CHAN_VOLUMES_MAX */

/* Auxiliary send: one entry for each channel and send.  The low four bits of `to` are the return's channel. */
typedef struct ms_fx_aux_entry { uint32_t to; float volume; } ms_fx_aux_entry;
typedef struct ms_fx_aux_send_param { uint32_t memory, channels, sends; } ms_fx_aux_send_param;
/* Auxiliary return: the head, then a buffer of one block for each channel. */
typedef struct ms_fx_aux_return_head {
	uint32_t mark, channels;           /* the mark: a send leaves memory alone that is not set up */
	uint32_t pad[2];
	float thru[MS_FX_CHANNELS];
} ms_fx_aux_return_head;
typedef struct ms_fx_aux_return_param { uint32_t memory; } ms_fx_aux_return_param;
#define MS_FX_AUX_MARK         0x61757872u
#define MS_FX_AUX_HEAD_BYTES   128
#define MS_FX_AUX_BUFFER_BYTES 4096

_Static_assert(sizeof(ms_fx_aux_entry) == 8 && sizeof(ms_fx_aux_return_head) == 48, "auxiliary memory");
_Static_assert(sizeof(ms_fx_compressor_record) == 48, "compressor record");
_Static_assert(sizeof(ms_fx_filter_channel) == 48 && sizeof(ms_fx_filter_channel) * MS_FX_CHANNELS == MS_FX_FILTER_BYTES, "filter memory");
_Static_assert(sizeof(ms_fx_para_eq_channel) * 2 == MS_FX_PARA_EQ_PAIR_BYTES && sizeof(ms_fx_meter_record) == 32, "equaliser memory, meter record");
_Static_assert(sizeof(ms_fx_filter_param) <= 128, "the PPU's part of a parameter block");
_Static_assert(sizeof(ms_fx_delay_set) == 256 && sizeof(ms_fx_delay_past) == 112, "delay head");
_Static_assert(sizeof(ms_fx_delay_head) == 960 && sizeof(ms_fx_delay_head) + MS_FX_LINE * 4 == MS_FX_DELAY_BYTES, "delay memory");

#endif
