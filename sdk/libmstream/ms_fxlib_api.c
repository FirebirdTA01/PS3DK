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
	to->b0 = (float)(b0 / a0); to->b1 = (float)(b1 / a0); to->b2 = (float)(b2 / a0);
	to->na1 = (float)(-a1 / a0); to->na2 = (float)(-a2 / a0);
	to->on = 1;
	/* Too close to 0 Hz, to half the rate or to an endless resonance, the filter would keep or amplify what
	 * it played before.  There it becomes the gain it tends to: the one at the other end. */
	if (!((a0 + a1 + a2) / a0 >= CLOSEST && (a0 - a1 + a2) / a0 >= CLOSEST && (a0 - a2) / a0 >= CLOSEST)) {
		const double gain = w < TWO_PI / 4.0 ? (b0 - b1 + b2) / (a0 - a1 + a2) : (b0 + b1 + b2) / (a0 + a1 + a2);
		memset(to, 0, sizeof *to);
		to->b0 = (float)gain;
		to->on = 1;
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

/* Compressor */

#define SAME(ours, theirs) (offsetof(ms_fx_compressor_record, ours) == offsetof(CellMSFXCompressorInfo, theirs))
_Static_assert(sizeof(ms_fx_compressor_record) == sizeof(CellMSFXCompressorInfo) && SAME(last_band, lastBand) && SAME(ratio, ratio) && SAME(threshold, threshold)
	&& SAME(makeup_gain, makeupGain) && SAME(current, CompressorCur) && SAME(mult_by, multBy) && SAME(soft_knee, softKnee), "compressor record");

static int compressor(void *addr, CellMSFXCompressorInfo *buffer, uint32_t calc)
{
	if (!addr || !buffer) return fail();
	*(ms_fx_compressor_param *)addr = (ms_fx_compressor_param){ (uint32_t)(uintptr_t)buffer, calc };
	return 0;
}

int cellMSFXCompressorInitCalc(void *addr, CellMSFXCompressorInfo *buffer)
{
	ms_set_error(0);
	if (addr && buffer) { buffer->CompressorCur = 1.0f; buffer->multBy = buffer->makeupGain; }
	return compressor(addr, buffer, 1);
}

int cellMSFXCompressorInitApply(void *addr, CellMSFXCompressorInfo *buffer)
{
	ms_set_error(0);
	return compressor(addr, buffer, 0);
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
