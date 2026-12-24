/* libmstream: the calls that set up the ready-made effects (effects/).  See docs/sdk/libmstream.md.
 *
 * The filters are the two-pole filters of the audio equaliser cookbook at 48000 Hz; which setting each
 * mode uses, the delay's rounding, the error codes and the memory sizes are measured. */
#include <math.h>
#include <stddef.h>
#include <string.h>

#include <cell/mstream.h>

#include "ms_fxlib.h"
#include "ms_names.h"

void ms_set_error(int err);

#define DELAY_SHORTEST_MS 5.4f
#define AUX_SENDS_MOST    1024          /* for each channel */
#define TWO_PI            6.283185307179586

static int fail(void) { ms_set_error(CELL_MS_ERROR_INVAL); return -1; }
static int channel_ok(int c) { return c >= 0 && c < MS_FX_CHANNELS; }

/* The set calls take ALL, -1, for every channel (measured); the get calls do not. */
#define ALL (-1)
static int slot_ok(int slot) { return slot == ALL || channel_ok(slot); }
static int first_of(int slot) { return slot == ALL ? 0 : slot; }
static int end_of(int slot, int count) { return slot == ALL ? count : slot + 1; }

/* The SPU runs the filters in steps of four samples with rounded products of the factors.  Poles that are
 * closer than this to the edge of what dies away would not stay inside it.  Every resonance from 1e-8 to
 * 1e8 is stable above 1.4e-6; a filter of two poles and an ordinary resonance gets there at 11 Hz. */
#define CLOSEST 2e-6

/* The integrators for y[n] = (b0 x[n] + b1 x[n-1] + b2 x[n-2] - a1 y[n-1] - a2 y[n-2]) / a0, which must die
 * away: g is the tangent of the corner, k the loss, m0 the gain at half the rate, m0 + m2 the one at 0 Hz. */
static void integrators(ms_fx_factors *to, double b0, double b1, double b2, double a0, double a1, double a2)
{
	const double at_0 = a0 + a1 + a2, at_half = a0 - a1 + a2, g = sqrt(at_0 / at_half), k = 2.0 * (a0 - a2) / (g * at_half);
	const double f = 1.0 / (1.0 + g * (g + k)), m0 = (b0 - b1 + b2) / at_half;
	to->a1 = (float)f; to->a2 = (float)(g * f); to->a3 = (float)(g * g * f);
	to->m0 = (float)m0;
	to->m1 = (float)(2.0 * (b0 - b2) / (g * at_half) - m0 * k);
	to->m2 = (float)((b0 + b1 + b2) / at_0 - m0);
	to->on = 1;
}

/* Returns -1, with the filter off, for a mode it does not know. */
static int factors(ms_fx_factors *to, const CellMSFXFilter *s)
{
	memset(to, 0, sizeof *to);
	/* Outside these limits the filter would grow without end. */
	double hz = s->fFrequency, q = s->fResonance, db = s->fGain;
	if (!(hz > 0.0)) hz = 0.0;
	if (hz > MS_FX_RATE / 2.0) hz = MS_FX_RATE / 2.0;
	if (!(q > 0.001)) q = 0.001;
	if (!(db > -200.0)) db = db <= -200.0 ? -200.0 : 0.0;
	if (db > 200.0) db = 200.0;
	const double w = TWO_PI * hz / MS_FX_RATE, cs = cos(w), sn = sin(w), a = sn / (2.0 * q), amp = pow(10.0, db / 40.0);
	double b0, b1, b2, a0 = 1.0 + a, a1 = -2.0 * cs, a2 = 1.0 - a;
	switch (s->FilterMode) {
	case CELL_MSFX_FILTERMODE_OFF:
		return 0;
	case CELL_MSFX_FILTERMODE_LOWPASS_RESONANT:
	case CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED: {
		const double level = s->FilterMode == CELL_MSFX_FILTERMODE_LOWPASS_RESONANT || q <= 0.7 ? 1.0 : pow(0.7 / q, 0.25);
		b0 = b2 = level * (1.0 - cs) / 2.0; b1 = 2.0 * b0;
		break;
	}
	case CELL_MSFX_FILTERMODE_HIGHPASS_RESONANT:
		b0 = b2 = (1.0 + cs) / 2.0; b1 = -2.0 * b0;
		break;
	case CELL_MSFX_FILTERMODE_BANDPASS_PEAK: {
		const double wide = sn / (2.0 * amp);       /* the resonance is not used */
		b0 = amp * amp * wide; b1 = 0.0; b2 = -b0; a0 = 1.0 + wide; a2 = 1.0 - wide;
		break;
	}
	case CELL_MSFX_FILTERMODE_BANDPASS_ZERO:
		b0 = a; b1 = 0.0; b2 = -a;
		break;
	case CELL_MSFX_FILTERMODE_NOTCH:
		b0 = b2 = 1.0; b1 = a1;
		break;
	case CELL_MSFX_FILTERMODE_PEAK:
		b0 = 1.0 + a * amp; b1 = a1; b2 = 1.0 - a * amp; a0 = 1.0 + a / amp; a2 = 1.0 - a / amp;
		break;
	case CELL_MSFX_FILTERMODE_HIGHSHELF:
	case CELL_MSFX_FILTERMODE_LOWSHELF: {           /* slope 1; the resonance is not used */
		const double k = s->FilterMode == CELL_MSFX_FILTERMODE_LOWSHELF ? 1.0 : -1.0, r = sqrt(2.0 * amp) * sn;
		const double up = amp + 1.0, down = k * (amp - 1.0);
		b0 = amp * (up - down * cs + r); b1 = 2.0 * k * amp * (amp - 1.0 - k * up * cs); b2 = amp * (up - down * cs - r);
		a0 = up + down * cs + r; a1 = -2.0 * k * (amp - 1.0 + k * up * cs); a2 = up + down * cs - r;
		break;
	}
	case CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE:
	case CELL_MSFX_FILTERMODE_HIGHPASS_ONEPOLE: {
		const double e = exp(-w);
		if (s->FilterMode == CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE) { b0 = 1.0 - e; b1 = 0.0; }
		else { b0 = (1.0 + e) / 2.0; b1 = -b0; }
		b2 = 0.0; a0 = 1.0; a1 = -e; a2 = 0.0;
		break;
	}
	case CELL_MSFX_FILTERMODE_ALLPASS:
		b0 = a2; b1 = a1; b2 = a0;
		break;
	default:
		return -1;
	}
	/* Too close to 0 Hz, to half the rate or to an endless resonance, the filter would keep or amplify what
	 * it played before.  There it becomes the gain it tends to: the one at the other end. */
	if (!((a0 + a1 + a2) / a0 >= CLOSEST && (a0 - a1 + a2) / a0 >= CLOSEST && (a0 - a2) / a0 >= CLOSEST)) {
		const double gain = w < TWO_PI / 4.0 ? (b0 - b1 + b2) / (a0 - a1 + a2) : (b0 + b1 + b2) / (a0 + a1 + a2);
		integrators(to, gain, 0.0, 0.0, 1.0, 0.0, 0.0);
	} else {
		integrators(to, b0, b1, b2, a0, a1, a2);
	}
	return 0;
}

/* Filter */

static void *memory_of(uint32_t ea) { return (void *)(uintptr_t)ea; }

static int filter_set(ms_fx_filter_param *p, const CellMSFXFilter *s, int c)
{
	ms_fx_factors f;
	const int bad = factors(&f, s);
	((ms_fx_filter_channel *)memory_of(p->memory))[c].factors = f;
	p->mode[c] = (uint8_t)s->FilterMode;
	p->setting[c][0] = s->fFrequency; p->setting[c][1] = s->fResonance; p->setting[c][2] = s->fGain;
	return bad;
}

int cellMSFXFilterInit(void *paramList, void *pFilterMemBlock, const CellMSFXFilter *pSettings)
{
	ms_set_error(0);
	ms_fx_filter_param *p = paramList;
	if (!p || !pFilterMemBlock || !pSettings) return fail();
	memset(p, 0, sizeof *p);
	memset(pFilterMemBlock, 0, MS_FX_FILTER_BYTES);
	p->memory = (uint32_t)(uintptr_t)pFilterMemBlock;
	int bad = 0;
	for (int c = 0; c < MS_FX_CHANNELS; c++) bad |= filter_set(p, pSettings, c);
	return bad ? fail() : 0;
}

int cellMSFXFilterSet(void *paramList, const CellMSFXFilter *pSettings, int slot)
{
	ms_set_error(0);
	ms_fx_filter_param *p = paramList;
	if (!p || !pSettings || !slot_ok(slot) || !p->memory) return fail();
	int bad = 0;
	for (int c = first_of(slot); c < end_of(slot, MS_FX_CHANNELS); c++) bad |= filter_set(p, pSettings, c);
	return bad ? fail() : 0;
}

int cellMSFXFilterGet(void *addr, CellMSFXFilter *pSettings, int slot)
{
	ms_set_error(0);
	const ms_fx_filter_param *p = addr;
	if (!p || !pSettings || !channel_ok(slot)) return fail();
	pSettings->FilterMode = (CELL_MSFX_FILTERMODE)p->mode[slot];
	pSettings->fFrequency = p->setting[slot][0]; pSettings->fResonance = p->setting[slot][1]; pSettings->fGain = p->setting[slot][2];
	return 0;
}

int cellMSFXFilterGetNeededMemorySize(const int maxChannel)
{
	ms_set_error(0);
	if (maxChannel < 1 || maxChannel > MS_FX_CHANNELS) return fail();
	return MS_FX_FILTER_BYTES;
}

/* Parametric equaliser */

/* The two low-pass filters for a bass channel have a fixed corner.  These are the standard designs with the
 * measured response: six poles, Chebyshev type II, 90 dB down from 375 Hz; eight poles, elliptic, 0.1 dB of
 * ripple up to 120 Hz, then 96 dB down.  Each row has a gain of 1 at 0 Hz, the first of the eight poles
 * 0.1 dB less. */
static const double lfe6[3][5] = {
	{ 0.0069821921861623875, -0.013715370228414342, 0.0069821921861623858, 1.9696040724997328, -0.96985308664364323 },
	{ 0.049691326127772023, -0.099143374851424368, 0.049691326127772009, 1.9785545764680197, -0.97879385387213935 },
	{ 0.089430708371028927, -0.17863051196071847, 0.089430708371028914, 1.992278708926311, -0.99250961370765034 } };
static const double lfe8[4][5] = {
	{ 0.0030917502429416857, -0.0061384871081249532, 0.0030917502429416857, 1.9887875687365009, -0.98883258211425928 },
	{ 0.062392212256571676, -0.12466499443571502, 0.062392212256571655, 1.9913696382366197, -0.99148906831404804 },
	{ 0.22355906025983988, -0.44691047836684111, 0.22355906025983988, 1.9948767250798096, -0.99508436723264826 },
	{ 0.36853711656556437, -0.73681389282062049, 0.36853711656556432, 1.9981773928825639, -0.99843773319307205 } };
#define LFE8_LEVEL 0.98855309465695489                /* -0.1 dB */

static int para_eq_set(ms_fx_para_eq_channel *to, const CellMSFXParaEQ *s)
{
	ms_fx_factors f[MS_FX_PARA_EQ_FILTERS];
	for (int k = 0; k < MS_FX_PARA_EQ_FILTERS; k++) if (factors(&f[k], &s->Filters[k])) return -1;
	for (int k = 0; k < MS_FX_PARA_EQ_FILTERS; k++) to->filter[k].factors = f[k];
	return 0;
}

int cellMSFXParaEQGetNeededMemorySize(const int maxChannel)
{
	ms_set_error(0);
	if (maxChannel < 1 || maxChannel > MS_FX_CHANNELS) return fail();
	return (maxChannel + 1) / 2 * MS_FX_PARA_EQ_PAIR_BYTES;
}

int cellMSFXParaEQInit(void *paramList, void *pParaEQMemBlock, const CellMSFXParaEQ *pSettings, const int numActiveChannels)
{
	ms_set_error(0);
	ms_fx_para_eq_param *p = paramList;
	ms_fx_para_eq_channel *m = pParaEQMemBlock;
	if (p) p->channels = 0;                          /* the sound passes until everything is set */
	if (!p || !m || !pSettings || numActiveChannels < 1 || numActiveChannels > MS_FX_CHANNELS) return fail();
	memset(m, 0, (size_t)(numActiveChannels + 1) / 2 * MS_FX_PARA_EQ_PAIR_BYTES);
	for (int c = 0; c < numActiveChannels; c++) if (para_eq_set(&m[c], pSettings)) return fail();
	p->memory = (uint32_t)(uintptr_t)m;
	__sync_synchronize();
	p->channels = (uint32_t)numActiveChannels;
	return 0;
}

/* Unlike the other set calls these two take no -1 (measured). */
static ms_fx_para_eq_channel *para_eq_channel(void *paramList, int slot)
{
	const ms_fx_para_eq_param *p = paramList;
	return p && slot >= 0 && slot < (int)p->channels ? (ms_fx_para_eq_channel *)memory_of(p->memory) + slot : 0;
}

int cellMSFXParaEQSet(void *paramList, const CellMSFXParaEQ *pSettings, int slot)
{
	ms_set_error(0);
	ms_fx_para_eq_channel *c = para_eq_channel(paramList, slot);
	return c && pSettings && !para_eq_set(c, pSettings) ? 0 : fail();
}

int cellMSFXParaEQSetLFE(void *paramList, const int slot, const CELL_MSFX_FILTERMODE nLFE_Mode)
{
	ms_set_error(0);
	ms_fx_para_eq_channel *c = para_eq_channel(paramList, slot);
	const int eight = nLFE_Mode == CELL_MSFX_FILTERMODE_LFE_8_POLE;
	if (!c || (!eight && nLFE_Mode != CELL_MSFX_FILTERMODE_LFE_6_POLE)) return fail();
	for (int k = 0; k < MS_FX_PARA_EQ_FILTERS; k++) {
		ms_fx_factors f;
		memset(&f, 0, sizeof f);
		if (eight || k < 3) {
			const double *d = eight ? lfe8[k] : lfe6[k], level = eight && !k ? LFE8_LEVEL : 1.0;
			integrators(&f, d[0] * level, d[1] * level, d[2] * level, 1.0, -d[3], -d[4]);
		}
		c->filter[k].factors = f;
	}
	return 0;
}

/* Graphic equaliser: the parameter block has the addresses of the application's tables. */

static int eq_set(void *addr, float *buffer, int slot)
{
	if (!addr || !slot_ok(slot)) return fail();
	for (int c = first_of(slot); c < end_of(slot, MS_FX_CHANNELS); c++) ((ms_fx_eq_param *)addr)->table[c] = (uint32_t)(uintptr_t)buffer;
	return 0;
}

/* Leaves the last error as it was when it succeeds (measured). */
int cellMSFXEQInit(void *addr, float *buffer)
{
	return eq_set(addr, buffer, ALL);
}

int cellMSFXEQSet(void *addr, float *buffer, int slot)
{
	ms_set_error(0);
	return eq_set(addr, buffer, slot);
}

float *cellMSFXEQGet(void *addr, int slot)
{
	ms_set_error(0);
	if (!addr || !channel_ok(slot)) { (void)fail(); return 0; }
	return memory_of(((const ms_fx_eq_param *)addr)->table[slot]);
}

/* Meter */

_Static_assert(sizeof(CellMSFXMeter) == sizeof(ms_fx_meter_record) && offsetof(CellMSFXMeter, fPeakLinearLastFrame) == offsetof(ms_fx_meter_record, peak)
	&& offsetof(CellMSFXMeter, fAverageRMS) == offsetof(ms_fx_meter_record, average) && offsetof(CellMSFXMeter, nMaxSampsOverThreshold) == offsetof(ms_fx_meter_record, max_over), "meter record");

int cellMSFXMeterInit(void *pParamAddrSlot1, const int nChans, const float fThreshold, CellMSFXMeter *pOutputArray)
{
	ms_set_error(0);
	ms_fx_meter_param *p = pParamAddrSlot1;
	if (p) p->channels = 0;
	if (!p || !pOutputArray || nChans < 1 || nChans > MS_FX_CHANNELS) return fail();
	memset(pOutputArray, 0, (size_t)nChans * sizeof *pOutputArray);
	for (int c = 0; c < nChans; c++) pOutputArray[c].fThresholdLinear = fThreshold;
	p->records = (uint32_t)(uintptr_t)pOutputArray;
	__sync_synchronize();
	p->channels = (uint32_t)nChans;
	return 0;
}

/* Distortion: the record is the parameter block. */

_Static_assert(sizeof(CellMSFXDistortion) == sizeof(ms_fx_distortion_param), "distortion record");

static int distortion_set(void *addr, const CellMSFXDistortion *data)
{
	if (!addr || !data) return fail();
	memcpy(addr, data, sizeof *data);
	return 0;
}

int cellMSFXDistortionInit(void *addr, CellMSFXDistortion *data)
{
	ms_set_error(0);
	return distortion_set(addr, data);
}

int cellMSFXDistortionSet(void *addr, CellMSFXDistortion *data)
{
	ms_set_error(0);
	return distortion_set(addr, data);
}

int cellMSFXDistortionGet(void *addr, CellMSFXDistortion *data)
{
	ms_set_error(0);
	if (!addr || !data) return fail();
	memcpy(data, addr, sizeof *data);
	return 0;
}

/* Delay */

static int delay_set(ms_fx_delay_head *h, const CellMSFXDelay *s)
{
	ms_fx_delay_set to;
	memset(&to, 0, sizeof to);
	for (int t = 0; t < MS_FX_TAPS; t++) {          /* also a tap that nobody hears (measured) */
		if (!(s->TapDelayMs[t] >= DELAY_SHORTEST_MS)) return -1;
		/* Rounded down to a multiple of four samples (measured); the line holds one second. */
		const float n = s->TapDelayMs[t] * (MS_FX_RATE / 1000.0f);
		to.samples[t] = n < (float)MS_FX_LINE ? (uint32_t)n & ~3u : MS_FX_LINE;
		to.volume[t] = s->TapVolume[t];
		to.feedback[t] = s->TapFeedback[t];
		if (factors(&to.tap[t], &s->TapFilters[t])) return -1;
	}
	for (int k = 0; k < 2; k++) if (factors(&to.in[k], &s->InFilters[k])) return -1;
	to.dry = s->DryVolume;
	to.input = s->InputVolume;
	h->set = to;
	return 0;
}

int cellMSFXDelayGetNeededMemorySize(int numDelays)
{
	ms_set_error(0);
	if (numDelays < 1 || numDelays > MS_FX_CHANNELS) return fail();
	return numDelays * MS_FX_DELAY_BYTES;
}

int cellMSFXDelayInit(void *paramList, void *pDelayMemBlock, const CellMSFXDelay *pParams, int numActiveDelayChannels)
{
	ms_set_error(0);
	ms_fx_delay_param *p = paramList;
	ms_fx_delay_head *h = pDelayMemBlock;
	if (p) p->channels = 0;                          /* the sound passes until everything is set */
	if (!p || !h || !pParams || numActiveDelayChannels < 1 || numActiveDelayChannels > MS_FX_CHANNELS) return fail();
	memset(h, 0, (size_t)numActiveDelayChannels * MS_FX_DELAY_BYTES);
	h->channels = (uint32_t)numActiveDelayChannels;
	for (int c = 0; c < numActiveDelayChannels; c++) if (delay_set(&h[c], pParams)) return fail();
	p->memory = (uint32_t)(uintptr_t)h;
	__sync_synchronize();
	p->channels = (uint32_t)numActiveDelayChannels;
	return 0;
}

int cellMSFXDelaySetParams(void *pDelayMemBlock, const CellMSFXDelay *pParams, int nSlot)
{
	ms_set_error(0);
	ms_fx_delay_head *h = pDelayMemBlock;
	if (!h || !pParams || !slot_ok(nSlot) || nSlot >= (int)h->channels) return fail();
	for (int c = first_of(nSlot); c < end_of(nSlot, (int)h->channels); c++) if (delay_set(&h[c], pParams)) return fail();
	return 0;
}

/* Reverb: a design of this library.  Its loudness by time, its decay and what the settings do to them
 * are fitted to measurements; the reflections, line lengths and formulas are its own. */

static float unit(float v) { return v > 0.0f ? v < 1.0f ? v : 1.0f : 0.0f; }     /* not a number: 0 */

/* Through the values at 0, 0.25, 0.5 and 1. */
static float curve(float v, const float at[4])
{
	if (v < 0.25f) return at[0] + (at[1] - at[0]) * v * 4.0f;
	if (v < 0.5f) return at[1] + (at[2] - at[1]) * (v - 0.25f) * 4.0f;
	return at[2] + (at[3] - at[2]) * (v - 0.5f) * 2.0f;
}

/* A volume may be anything but no number or endless. */
static float volume_of(float v) { return isfinite(v) ? v : 0.0f; }

/* 1 Hz to just below half the rate: beyond that a filter would keep or lose everything. */
static ms_fx_factors corner(float hz, int high)
{
	const double at = hz > 1.0f ? hz < 23900.0f ? (double)hz : 23900.0 : 1.0;
	const double g = tan(TWO_PI / 2.0 * at / MS_FX_RATE), k = sqrt(2.0), a1 = 1.0 / (1.0 + g * (g + k));     /* no resonance */
	return (ms_fx_factors){ (float)a1, (float)(g * a1), (float)(g * g * a1), high ? 1.0f : 0.0f, high ? (float)-k : 0.0f, high ? -1.0f : 1.0f, 1, 0 };
}

/* How much of the reflections or of the tail the balance leaves: 0 to 1. */
static float share(float v) { return v + v * (1.0f - v) * (1.387f * v - 0.533f); }

static void reverb_set(ms_fx_reverb_head *h, const CellMSFXReverbParams *s)
{
	static const uint16_t length[MS_FX_REVERB_LINES] = MS_FX_REVERB_LENGTHS;
	static const struct { uint16_t at; int16_t side; float gain; } tap[MS_FX_REVERB_TAPS] = {
		{ 1031, -1, 0.188f }, { 1277, 1, -0.144f }, { 1571, 0, 0.166f }, { 1873, -1, -0.133f }, { 3067, 1, 0.221f }, { 3389, 0, -0.210f }, { 5113, -1, 0.210f } };
	static const struct { uint16_t at; float gain; } feed[MS_FX_REVERB_FEEDS] = { { 1801, 0.2f }, { 2609, -0.6f }, { 4111, 0.7f } };
	static const float first[4] = { 2.32f, 1.57f, 1.0f, 1.0f }, then[4] = { 1.42f, 1.06f, 1.0f, 1.0f }, tail[4] = { 1.30f, 1.0f, 1.0f, 1.0f };
	static const float diffusion[4] = { 1.0f, 0.60f, 0.44f, 0.38f };
	ms_fx_reverb_set to;
	memset(&to, 0, sizeof to);
	to.in[0] = corner(s->fLowPassHz, 0);
	to.in[1] = corner(s->fHighPassHz, 1);

	const float ms = s->fPreDelayMs > 0.0f ? s->fPreDelayMs : 0.0f;
	const uint32_t pre = ms < 148.0f ? (uint32_t)(ms * 48.0f) : MS_FX_REVERB_PRE;
	const float mix = unit(s->fEarlyLate), front = unit(s->fFrontBack), wet = volume_of(s->fWetVolume), early = wet * share(1.0f - mix);
	const int shift = (int)lroundf((0.5f - unit(s->fLeftRight)) * 6.0f);
	for (int t = 0; t < MS_FX_REVERB_TAPS; t++) {
		to.tap_at[t] = pre + (uint32_t)(tap[t].at + tap[t].side * shift);
		to.tap[t] = early * tap[t].gain * curve(front, tap[t].at < 2400 ? first : then);
	}
	for (int t = 0; t < MS_FX_REVERB_FEEDS; t++) {
		to.tap_at[MS_FX_REVERB_TAPS + t] = pre + feed[t].at;
		to.tap[MS_FX_REVERB_TAPS + t] = feed[t].gain;
	}
	to.late = wet * share(mix) * 0.278f * curve(unit(s->fDiffusion), diffusion) * curve(front, tail);
	to.dry = volume_of(s->fDryVolume);

	/* A turn through a line loses what the decay takes in that time: 60 dB in 1/rate seconds, and from half
	 * the damping on some more in all bands.  A low-pass in each line takes the treble. */
	const float room = unit(s->fRoomSize), damping = unit(s->fDamping), over = damping > 0.5f ? damping - 0.5f : 0.0f;
	const double rate = 1.333 - 1.254 * (double)room;
	to.pole = over > 0.0f ? 0.3f + 0.4f * over : 0.6f * damping;
	for (int i = 0; i < MS_FX_REVERB_LINES; i++) to.line[i] = (float)pow(10.0, -(3.0 * rate + 6.0 * (double)over) * length[i] / MS_FX_RATE);
	h->set = to;
}

int cellMSFXReverbGetNeededMemorySize(int numReverbs)
{
	ms_set_error(0);
	if (numReverbs < 1 || numReverbs > MS_FX_CHANNELS) return fail();
	return numReverbs * MS_FX_REVERB_BYTES;
}

static ms_fx_reverb_head *reverb_of(void *memory, int c) { return (ms_fx_reverb_head *)((char *)memory + c * MS_FX_REVERB_BYTES); }

int cellMSFXReverbInit(void *addr, void *pReverbMemBlock, const CellMSFXReverbParams *pParams, int numActiveReverbChannels)
{
	ms_set_error(0);
	ms_fx_reverb_param *p = addr;
	if (p) p->channels = 0;                          /* the sound passes until everything is set */
	if (!p || !pReverbMemBlock || !pParams || numActiveReverbChannels < 1 || numActiveReverbChannels > MS_FX_CHANNELS) return fail();
	memset(pReverbMemBlock, 0, (size_t)numActiveReverbChannels * MS_FX_REVERB_BYTES);
	reverb_of(pReverbMemBlock, 0)->channels = (uint32_t)numActiveReverbChannels;
	for (int c = 0; c < numActiveReverbChannels; c++) reverb_set(reverb_of(pReverbMemBlock, c), pParams);
	p->memory = (uint32_t)(uintptr_t)pReverbMemBlock;
	__sync_synchronize();
	p->channels = (uint32_t)numActiveReverbChannels;
	return 0;
}

int cellMSFXReverbSetParams(void *pReverbMemBlock, const CellMSFXReverbParams *pParams, int slot)
{
	ms_set_error(0);
	if (!pReverbMemBlock || !pParams || !slot_ok(slot)) return fail();
	const int count = (int)reverb_of(pReverbMemBlock, 0)->channels;
	if (slot >= count) return fail();
	for (int c = first_of(slot); c < end_of(slot, count); c++) reverb_set(reverb_of(pReverbMemBlock, c), pParams);
	return 0;
}

/* Compressor */

#define SAME(ours, theirs) (offsetof(ms_fx_compressor_record, ours) == offsetof(CellMSFXCompressorInfo, theirs))
_Static_assert(sizeof(ms_fx_compressor_record) == sizeof(CellMSFXCompressorInfo) && SAME(last_band, lastBand) && SAME(ratio, ratio) && SAME(threshold, threshold)
	&& SAME(makeup_gain, makeupGain) && SAME(current, CompressorCur) && SAME(mult_by, multBy) && SAME(soft_knee, softKnee), "compressor record");

/* The platform refuses other bands in the set-up, and nothing else in a record (measured). */
static int bands_ok(const CellMSFXCompressorInfo *r)
{
	return r->firstBand >= 0 && r->firstBand <= r->lastBand && r->lastBand < 512;
}

static int compressor(void *addr, CellMSFXCompressorInfo *buffer, uint32_t calc)
{
	ms_fx_compressor_param *p = addr;
	if (p) p->record = 0;                            /* the sound passes until everything is set */
	if (!p || !buffer || !bands_ok(buffer)) return fail();
	if (calc) buffer->CompressorCur = 1.0f;          /* multBy stays (measured) */
	p->calc = calc;
	__sync_synchronize();
	p->record = (uint32_t)(uintptr_t)buffer;
	return 0;
}

int cellMSFXCompressorInitCalc(void *addr, CellMSFXCompressorInfo *buffer)
{
	ms_set_error(0);
	return compressor(addr, buffer, 1);
}

int cellMSFXCompressorInitApply(void *addr, CellMSFXCompressorInfo *buffer)
{
	ms_set_error(0);
	return compressor(addr, buffer, 0);
}

/* Compressor for the channels of a bus */

_Static_assert(CELL_MSFX_COMPRESSOR_PEAK_MODE == MS_FX_COMPRESSOR_PEAK && CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_MAX == MS_FX_COMPRESSOR_MAX, "compressor flags");

static int multi(ms_fx_multi_param *p, CellMSFXCompressorInfo *records, int channels, uint32_t calc)
{
	if (p) p->channels = 0;                          /* the sound passes until everything is set */
	if (!p || !records || channels < 1 || channels > MS_FX_CHANNELS) return fail();
	for (int c = 0; c < channels; c++) if (!bands_ok(&records[c])) return fail();
	if (calc) for (int c = 0; c < channels; c++) { records[c].CompressorCur = 1.0f; records[c].multBy = records[c].makeupGain; }
	p->records = (uint32_t)(uintptr_t)records;
	p->calc = calc;
	memset(p->inputs, 0, sizeof p->inputs);
	__sync_synchronize();
	p->channels = (uint32_t)channels;
	return 0;
}
int cellMSFXMultiCompressorInitCalc(void *addr, CellMSFXCompressorInfo *pBuffers, const int nChannels)
{
	ms_set_error(0);
	return multi(addr, pBuffers, nChannels, 1);
}
int cellMSFXMultiCompressorInitApply(void *addr, CellMSFXCompressorInfo *pBuffers, const int nChannels)
{
	ms_set_error(0);
	return multi(addr, pBuffers, nChannels, 0);
}
int cellMSFXMultiCompressorApplyAddInput(void *addr, const int nApplyChannel, const int nCalcChannel)
{
	ms_set_error(0);
	ms_fx_multi_param *p = addr;
	if (!p || nApplyChannel < 0 || nApplyChannel >= (int)p->channels || !channel_ok(nCalcChannel)) return fail();
	p->inputs[nApplyChannel] |= (uint8_t)(1 << nCalcChannel);
	return 0;
}
int cellMSFXMultiCompressorApplyResetInputs(void *addr, const int nApplyChannel)
{
	ms_set_error(0);
	ms_fx_multi_param *p = addr;
	if (!p || nApplyChannel < 0 || nApplyChannel >= (int)p->channels) return fail();
	p->inputs[nApplyChannel] = 0;
	return 0;
}

/* Ring modulator */

int cellMSFXRingModInit(void *addr, float hz, float amplitude)
{
	ms_set_error(0);
	ms_fx_ringmod_param *p = addr;
	if (!p) return fail();
	for (int c = 0; c < MS_FX_CHANNELS; c++) p[c] = (ms_fx_ringmod_param){ hz, amplitude };
	return 0;
}

int cellMSFXRingModSetFrequency(void *addr, float hz, int slot)
{
	ms_set_error(0);
	if (!addr || !slot_ok(slot)) return fail();
	for (int c = first_of(slot); c < end_of(slot, MS_FX_CHANNELS); c++) ((ms_fx_ringmod_param *)addr)[c].hz = hz;
	return 0;
}

int cellMSFXRingModSetAmplitude(void *addr, float amplitude, int slot)
{
	ms_set_error(0);
	if (!addr || !slot_ok(slot)) return fail();
	for (int c = first_of(slot); c < end_of(slot, MS_FX_CHANNELS); c++) ((ms_fx_ringmod_param *)addr)[c].amplitude = amplitude;
	return 0;
}

int cellMSFXRingModGetFrequency(void *addr, float *hz, int slot)
{
	ms_set_error(0);
	if (!addr || !hz || !channel_ok(slot)) return fail();
	*hz = ((const ms_fx_ringmod_param *)addr)[slot].hz;
	return 0;
}

int cellMSFXRingModGetAmplitude(void *addr, float *amplitude, int slot)
{
	ms_set_error(0);
	if (!addr || !amplitude || !channel_ok(slot)) return fail();
	*amplitude = ((const ms_fx_ringmod_param *)addr)[slot].amplitude;
	return 0;
}

/* Soft clip */

static int softclip_set(void *paramList, const CellMSFXSoftClipper *pSettings, int nSlot)
{
	if (!paramList || !pSettings || !slot_ok(nSlot)) return fail();
	for (int c = first_of(nSlot); c < end_of(nSlot, MS_FX_CHANNELS); c++) ((ms_fx_softclip_param *)paramList)[c] = (ms_fx_softclip_param){ pSettings->fDrive, pSettings->fGain };
	return 0;
}

int cellMSFXSoftClipSet(void *paramList, const CellMSFXSoftClipper *pSettings, const int nSlot)
{
	ms_set_error(0);
	return softclip_set(paramList, pSettings, nSlot);
}

int cellMSFXSoftClipInit(void *paramList, const CellMSFXSoftClipper *pSettings, const int nChannels)
{
	ms_set_error(0);
	if (!paramList || !pSettings || nChannels < 1 || nChannels > MS_FX_CHANNELS) return fail();
	for (int c = 0; c < nChannels; c++) (void)softclip_set(paramList, pSettings, c);
	return 0;
}

/* Auxiliary send and return.  The sends' memory also keeps its two counts: the calls that change a send
 * get this memory only, not the parameters. */

typedef struct aux_send_head { uint32_t channels, sends, pad[2]; } aux_send_head;

static int misaligned(const void *p) { return ((uintptr_t)p & 15) != 0; }

int cellMSFXAuxSendGetNeededMemorySize(const CellMSFXAuxSend *pInfo)
{
	ms_set_error(0);
	if (!pInfo || !(pInfo->nSendChannels >= 1 && pInfo->nSendChannels <= MS_FX_CHANNELS)
	    || pInfo->nSendsPerChannel < 1 || pInfo->nSendsPerChannel > AUX_SENDS_MOST) return fail();
	return (16 + 12 * pInfo->nSendChannels * pInfo->nSendsPerChannel + 127) & ~127;      /* measured */
}

int cellMSFXAuxSendInit(void *paramList, void *pAuxSendMemory, const CellMSFXAuxSend *pInfo)
{
	ms_set_error(0);
	ms_fx_aux_send_param *p = paramList;
	if (p) memset(p, 0, sizeof *p);                       /* refused: the effect only passes the sound */
	const int bytes = cellMSFXAuxSendGetNeededMemorySize(pInfo);
	if (bytes < 0 || !p || !pAuxSendMemory || misaligned(pAuxSendMemory)) return fail();
	aux_send_head *head = pAuxSendMemory;
	memset(head, 0, (size_t)bytes);
	head->channels = p->channels = (uint32_t)pInfo->nSendChannels;
	head->sends = p->sends = (uint32_t)pInfo->nSendsPerChannel;
	p->memory = (uint32_t)(uintptr_t)(head + 1);
	return 0;
}

static ms_fx_aux_entry *sends_of(void *memory, int channel)
{
	aux_send_head *head = memory;
	return head && channel >= 0 && (uint32_t)channel < head->channels ? (ms_fx_aux_entry *)(head + 1) + (uint32_t)channel * head->sends : 0;
}

int cellMSFXAuxSendSet(void *pAuxSendMemory, const int nSendChannel, const int nSendIndex, const void *pAuxReturnMemory, const int nReturnChannel, const float fVolume)
{
	ms_set_error(0);
	ms_fx_aux_entry *e = sends_of(pAuxSendMemory, nSendChannel);
	if (!e || nSendIndex < 0 || (uint32_t)nSendIndex >= ((const aux_send_head *)pAuxSendMemory)->sends
	    || !channel_ok(nReturnChannel) || misaligned(pAuxReturnMemory)) return fail();
	e[nSendIndex].volume = fVolume;
	e[nSendIndex].to = pAuxReturnMemory ? (uint32_t)(uintptr_t)pAuxReturnMemory | (uint32_t)nReturnChannel : 0;
	return 0;
}

int cellMSFXAuxSendSetVolumes(void *pAuxSendMemory, const int nSendChannel, const float *pfVolumes, const int nVolumes)
{
	ms_set_error(0);
	ms_fx_aux_entry *e = sends_of(pAuxSendMemory, nSendChannel);
	if (!e || !pfVolumes || nVolumes < 0 || (uint32_t)nVolumes != ((const aux_send_head *)pAuxSendMemory)->sends) return fail();
	for (int i = 0; i < nVolumes; i++) e[i].volume = pfVolumes[i];
	return 0;
}

int cellMSFXAuxReturnGetNeededMemorySize(const int nReturnChannels)
{
	ms_set_error(0);
	if (nReturnChannels < 1 || nReturnChannels > MS_FX_CHANNELS) return fail();
	return MS_FX_AUX_HEAD_BYTES + nReturnChannels * MS_FX_AUX_BUFFER_BYTES;
}

int cellMSFXAuxReturnInit(void *paramList, void *pAuxReturnMemory, const int nReturnChannels, const int nCoreId)
{
	ms_set_error(0);
	ms_fx_aux_return_param *p = paramList;
	if (p) p->memory = 0;
	const int bytes = cellMSFXAuxReturnGetNeededMemorySize(nReturnChannels);
	if (bytes < 0 || !p || !pAuxReturnMemory || misaligned(pAuxReturnMemory) || nCoreId < 0 || !(nCoreId & CELL_MS_BUS_FLAG)) return fail();
	ms_fx_aux_return_head *head = pAuxReturnMemory;
	memset(head, 0, (size_t)bytes);
	head->channels = (uint32_t)nReturnChannels;
	for (int c = 0; c < MS_FX_CHANNELS; c++) head->thru[c] = 1.0f;
	head->mark = MS_FX_AUX_MARK;
	p->memory = (uint32_t)(uintptr_t)head;
	return 0;
}

int cellMSFXAuxReturnSetThruMix(void *paramList, const int nReturnChan, const float fThruMix)
{
	ms_set_error(0);
	const ms_fx_aux_return_param *p = paramList;
	if (!p || !p->memory || !channel_ok(nReturnChan)) return fail();
	((ms_fx_aux_return_head *)(uintptr_t)p->memory)->thru[nReturnChan] = fThruMix;
	return 0;
}
