/* Every call of libmstream that succeeds clears the last error, as measured.  cellMSCoreGetVolume1
 * and cellMSStreamSetPriorityBankMaxLimit leave it as it was, cellMSFXEQInit too.  The library is linked as it is; built
 * and run by tests/sdk/libmstream-lasterror-test.sh, which also checks that no call is missing here. */
#include <cell/mstream.h>
#include <cell/cell_audio_out.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "ms_api.h"
#include "ms_lock.h"

#define SEED 0x7a12ee
static int failures, checks;
static void cleared(const char *name)
{
	const int e = cellMSSystemGetLastError();
	checks++;
	if (e) { failures++; printf("KEPT %s 0x%x\n", name, (unsigned)e); }
}
static void kept(const char *name)
{
	const int e = cellMSSystemGetLastError();
	checks++;
	if (e != SEED) { failures++; printf("CHANGED %s 0x%x\n", name, (unsigned)e); }
}
/* Whatever way a call takes, the lock is free after it, and a call that uses the system has taken it. */
extern __thread int host_lock_depth;
extern __thread long host_lock_taken;
static int without_lock(const char *name)
{
	static const char *const list[] = { "cellMSSystemGetNeededMemorySize", "cellMSSystemConfigureSysUtil", "cellMSSystemConfigureSysUtilEx", "cellMSSystemInitSPUThread",
		"cellMSSystemInitSPURS", "cellMSSystemClose", "cellMSCoreSetRouting8", "cellMSCoreGetRouting8", "cellMSSystemGenerateCallbacks" /* only for an event */ };
	for (size_t i = 0; i < sizeof list / sizeof list[0]; i++) if (!strcmp(name, list[i])) return 1;
	return !strncmp(name, "cellMSEQ", 8) || !strncmp(name, "cellMSFX", 8) || !strncmp(name, "cellMSSulpha", 12);
}
static void lock_free(const char *name, long before, const char *way)
{
	checks++;
	if (host_lock_depth) { failures++; printf("LOCKED after %s (%s)\n", name, way); while (host_lock_depth) ms_unlock(); }
	if (!strcmp(name, "cellMSSystemSignalSPU") && !strcmp(way, "early")) return;   /* there is nothing to lock yet */
	if (!without_lock(name) && host_lock_taken == before) { failures++; printf("NO LOCK in %s (%s)\n", name, way); }
}
/* first without a system, so that it leaves early, then for good */
#define CALL(name, args) do { \
	if (ms_sys_live) { const long early = host_lock_taken; ms_sys_live = 0; (void)name args; ms_sys_live = 1; lock_free(#name, early, "early"); } \
	const long before = host_lock_taken; ms_set_error(SEED); (void)name args; const int err = cellMSSystemGetLastError(); lock_free(#name, before, "good"); ms_set_error(err); } while (0)
#define T(name, args) do { CALL(name, args); cleared(#name); } while (0)
#define K(name, args) do { CALL(name, args); kept(#name); } while (0)
/* a call this library always refuses: it says why instead */
#define N(name, args) do { CALL(name, args); checks++; \
	if (cellMSSystemGetLastError() != CELL_MS_ERROR_BADMODE) { failures++; printf("FAIL %s\n", #name); } } while (0)
#define EXPECT(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int cellAudioOutGetState(uint32_t o, uint32_t i, CellAudioOutState *st) { (void)o; (void)i; (void)st; return -1; }

static uint8_t elf[1024] __attribute__((aligned(128)));
static void put(int at, uint32_t v) { for (int i = 0; i < 4; i++) elf[at + i] = (uint8_t)(v >> (24 - 8 * i)); }
static void program(void)   /* an effect of 256 bytes */
{
	memcpy(elf, "\177ELF\1\2\1", 7);
	put(16, 2u << 16 | 23); put(24, 0x20); put(28, 52); put(40, 52u << 16 | 32); put(44, 1u << 16);
	put(52, 1); put(56, 0x100); put(52 + 16, 0x100); put(52 + 20, 0x100);
	memset(elf + 0x100, 0x11, 0x100);
}

static void more(int s, void *u, int type, void *b, int n) { (void)s; (void)u; (void)type; (void)b; (void)n; }

int main(void)
{
	static float curve[512] __attribute__((aligned(128))), out[64] __attribute__((aligned(128)));
	static float ring[8 * 256 * 8] __attribute__((aligned(128)));
	static uint64_t read_index = 4;   /* not the pair of blocks that is written first */
	static int16_t pcm[4096] __attribute__((aligned(128)));
	static char masks[8] = { 1, 2, 4, 8, 16, 32, 64, -128 };
	const CellMSSystemConfig cfg = { 8, 3, 2, CELL_MS_ROUTABLE_STREAMS_FLAG };
	T(cellMSSystemGetNeededMemorySize, (&cfg));
	setenv("MSTREAM_NO_MUTEX", "1", 1);   /* no mutex to be had: Init says so, and nothing is left */
	static uint8_t memory[1 << 20] __attribute__((aligned(128)));
	EXPECT(cellMSSystemInitSPUThread(memory, &cfg, 100) == -1 && cellMSSystemGetLastError() == CELL_MS_ERROR_RESOURCEUNAVAIL && !ms_sys_live && cellMSStreamOpen() == -1);
	unsetenv("MSTREAM_NO_MUTEX");
	void *mem = aligned_alloc(128, ((size_t)cellMSSystemGetNeededMemorySize(&cfg) + 127) & ~(size_t)127);
	CellAudioPortParam param;
	CellAudioPortConfig port;
	memset(&param, 0, sizeof param);
	memset(&port, 0, sizeof port);
	port.nChannel = CELL_AUDIO_PORT_8CH;
	port.nBlock = 8;
	port.portAddr = (uintptr_t)ring;
	port.readIndexAddr = (uintptr_t)&read_index;
	T(cellMSSystemInitSPUThread, (mem, &cfg, 100));
	EXPECT(ms_sys_live);
	T(cellMSSystemClose, ());
	T(cellMSSystemInitSPURS, (mem, &cfg, (const CellSpurs *)mem, (const uint8_t *)masks));
	EXPECT(ms_sys_live);
	T(cellMSSystemConfigureLibAudio, (&param, &port));
	T(cellMSSystemConfigureSysUtil, ());
	T(cellMSSystemConfigureSysUtilEx, (CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM));
	T(cellMSCoreRoutingInit, (1 << 1));

	const int F = CELL_MS_SUBBUS_2, M = CELL_MS_MASTER_BUS;
	int i0, i1;
	float f0, f1;
	T(cellMSStreamOpen, ());
	const int s = cellMSStreamOpen();
	EXPECT(s == 1);
	CellMSInfo in;
	memset(&in, 0, sizeof in);
	in.SubBusGroup = M;
	in.FirstBuffer = in.SecondBuffer = pcm;
	in.FirstBufferSize = in.SecondBufferSize = sizeof pcm;
	in.Pitch = 48000;
	in.numChannels = 1;
	in.inputType = CELL_MS_16BIT_BIG;
	T(cellMSStreamSetInfo, (s, &in));
	T(cellMSStreamGetInfo, (s, &in));
	T(cellMSStreamSetFirstRead, (s, pcm, sizeof pcm));
	T(cellMSStreamSetSecondRead, (s, pcm, sizeof pcm));
	T(cellMSStreamSetFirstReadSkip, (s, pcm, sizeof pcm, 0, 0));
	T(cellMSStreamSetSecondReadSkip, (s, pcm, sizeof pcm, 0, 0));
	T(cellMSStreamSetCallbackFunc, (s, more));
	T(cellMSStreamGetCallbackFunc, (s));
	T(cellMSStreamSetCallbackData, (s, pcm));
	T(cellMSStreamGetCallbackData, (s));
	T(cellMSStreamSetPitch, (s, 24000));
	T(cellMSStreamGetStatus, (s));
	T(cellMSStreamGetCurrentPlayPos, (s, &i0, &i1));
	T(cellMSStreamSetPriorityLevel, (s, 1.0f));
	T(cellMSStreamGetPriorityLevel, (s));
	T(cellMSStreamSetPriorityBank, (s, CELL_MS_PRIORITY_BANK_1));
	T(cellMSStreamGetPriorityBank, (s));
	T(cellMSStreamSetPriorityBankThreshold, (CELL_MS_PRIORITY_BANK_1, 1.0f));
	T(cellMSStreamGetPriorityBankThreshold, (CELL_MS_PRIORITY_BANK_1));
	K(cellMSStreamSetPriorityBankMaxLimit, (CELL_MS_PRIORITY_BANK_1, 4));
	T(cellMSStreamGetPriorityBankMaxLimit, (CELL_MS_PRIORITY_BANK_1));
	CellMSEnvelope env;
	memset(&env, 0, sizeof env);
	env.NumPoints = 2;
	env.Point[0].Y = env.Point[1].Y = 1.0f;
	env.Point[1].X = 1000;
	env.LoopStart = CELL_MS_ENVELOPE_NO_LOOP;
	env.ReleaseRate = 1;
	T(cellMSEnvSetup, (s, &env));
	T(cellMSStreamSetEnvBypass, (s, CELL_MS_NOTBYPASSED));
	T(cellMSStreamGetEnvBypass, (s));
	T(cellMSStreamGetCurrentEnv, (s));

	T(cellMSStreamSetRouting, (s, F, 1.0f));
	T(cellMSStreamSetRoutingDry, (s, F, 1.0f));
	T(cellMSStreamSetRoutingWet, (s, F, 1.0f));
	N(cellMSStreamSetRouting8, (s, F, out));
	N(cellMSStreamSetRoutingDry8, (s, F, out));
	N(cellMSStreamSetRoutingWet8, (s, F, out));
	T(cellMSStreamGetRouting, (s, F));
	T(cellMSStreamGetRoutingMask, (s));
	T(cellMSStreamGetRoutingWetDry, (s, F, &f0, &f1));
	T(cellMSStreamSetWetInGains, (s, out));
	T(cellMSStreamClearRouting, (s, CELL_MS_DRY));
	T(cellMSCoreSetRouting, (F, M, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 1.0f));
	T(cellMSCoreGetRouting, (F, M, &i0, &i1, &f0, &f1));
	N(cellMSCoreSetRouting8, (F, M, CELL_MS_DRY, CELL_MS_ROUTE_ON, out, out));
	N(cellMSCoreGetRouting8, (F, M, &i0, &i1, out, out));

	T(cellMSCoreSetVolume1, (s, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 1.0f));
	K(cellMSCoreGetVolume1, (s, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0));
	T(cellMSCoreSetVolume8, (s, CELL_MS_DRY, CELL_MS_CHANNEL_0, out));
	T(cellMSCoreGetVolume8, (s, CELL_MS_DRY, CELL_MS_CHANNEL_0));
	T(cellMSCoreSetVolume64, (s, CELL_MS_DRY, out));
	T(cellMSCoreGetVolume64, (s, CELL_MS_DRY));
	T(cellMSCoreSetBypass, (s, CELL_MS_DRY, CELL_MS_NOTBYPASSED));
	T(cellMSCoreGetBypass, (s, CELL_MS_DRY));
	T(cellMSCoreSetWetInGain, (s, 1.0f));
	T(cellMSCoreGetWetInGain, (s));
	T(cellMSCoreSetEQ, (s, curve));
	T(cellMSCoreGetEQ, (s));
	T(cellMSCoreSetEQEnable, (s, 0, 0));
	T(cellMSCoreGetEQEnable, (s, 0));

	CellMSDSP d;
	program();
	T(cellMSDSPLoadDSPFromMemory, (elf, &d, CELL_MS_ALLOC_DSPHANDLE, CELL_MS_ALLOC_PAGE));
	EXPECT(d.handle == 0);
	T(cellMSCoreSetDSP, (F, CELL_MS_DSP_SLOT_0, d.handle));
	T(cellMSCoreGetDSPHandle, (F, CELL_MS_DSP_SLOT_0));
	T(cellMSCoreGetDSPParamAddr, (F, CELL_MS_DSP_SLOT_0));
	T(cellMSCoreSetMask, (F, (CELL_MS_DSPMASKS)0, CELL_MS_DSP_SLOT_0, 0, 1));
	T(cellMSCoreGetMask, (F, (CELL_MS_DSPMASKS)0, CELL_MS_DSP_SLOT_0, 0));
	T(cellMSCoreSetMasks, (F, (CELL_MS_DSPMASKS)0, CELL_MS_DSP_SLOT_0, masks));
	T(cellMSCoreGetMasks, (F, (CELL_MS_DSPMASKS)0, CELL_MS_DSP_SLOT_0));
	T(cellMSCoreBypassDSP, (F, CELL_MS_DSP_SLOT_0, CELL_MS_BYPASSED));
	T(cellMSDSPResetPage, (1));

	static CellEQPoint points[4];
	static CellEQMorphSection morph;
	CellEQSection section = { CELL_MS_EQ_LINE, 4, points };
	for (int i = 0; i < 4; i++) { points[i].x = 100.0f * (float)(i + 1); points[i].y = 100.0f; memset(points[i].Tag, i, 8); }
	T(cellMSEQGetFFTBand, (440.0f));
	T(cellMSEQSetPoint, (&section, 0, 100.0f, 50.0f));
	T(cellMSEQOffsetPoint, (&section, 0, 1.0f, 0.0f));
	T(cellMSEQGetPoint, (&section, 0));
	T(cellMSEQGetNumberOfPoints, (&section));
	T(cellMSEQSetTag, (&section, points[1].Tag, 200.0f, 50.0f));
	T(cellMSEQOffsetTag, (&section, points[1].Tag, 1.0f, 0.0f));
	T(cellMSEQGet512Points, (&section, curve));
	T(cellMSEQInitMorphEQ, (&morph, &section, &section));
	T(cellMSEQGet512PointsMorphed, (&morph, 0.5f, curve));

	/* the set-up calls of the ready-made effects keep 32-bit addresses */
	const size_t room = 2 * 192960;
	uint8_t *const low = (uint8_t *)(uintptr_t)0x20000000;
	if (mmap(low, room + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != low) { puts("FAIL no memory at a low address"); return 2; }
	uint8_t *const fxp = low + room;
	float fx0 = 0.0f;
	CellMSFXFilter filter = { CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 1000.0f, 1.0f, 0.0f };
	T(cellMSFXFilterGetNeededMemorySize, (8));
	T(cellMSFXFilterInit, (fxp, low, &filter));
	T(cellMSFXFilterSet, (fxp, &filter, 3));
	T(cellMSFXFilterGet, (fxp, &filter, 3));
	CellMSFXParaEQ four = { { filter, filter, filter, filter } };
	T(cellMSFXParaEQGetNeededMemorySize, (8));
	T(cellMSFXParaEQInit, (fxp, low, &four, 2));
	T(cellMSFXParaEQSet, (fxp, &four, 1));
	T(cellMSFXParaEQSetLFE, (fxp, 1, CELL_MSFX_FILTERMODE_LFE_8_POLE));
	K(cellMSFXEQInit, (fxp, (float *)low));
	T(cellMSFXEQSet, (fxp, (float *)low, 3));
	T(cellMSFXEQGet, (fxp, 3));
	T(cellMSFXMeterInit, (fxp, 2, 0.5f, (CellMSFXMeter *)low));
	CellMSFXDelay delay;
	memset(&delay, 0, sizeof delay);
	for (int t = 0; t < 4; t++) delay.TapDelayMs[t] = 10.0f;
	T(cellMSFXDelayGetNeededMemorySize, (2));
	T(cellMSFXDelayInit, (fxp, low, &delay, 2));
	T(cellMSFXDelaySetParams, (low, &delay, 1));
	const CellMSFXReverbParams reverb = { 1.0f, 0.0f, 10.0f, 20000.0f, 10.0f, 0.5f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f };
	T(cellMSFXReverbGetNeededMemorySize, (2));
	T(cellMSFXReverbInit, (fxp, low, &reverb, 2));
	T(cellMSFXReverbSetParams, (low, &reverb, 1));
	CellMSFXDistortion distortion = { 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f };
	T(cellMSFXDistortionInit, (fxp, &distortion));
	T(cellMSFXDistortionSet, (fxp, &distortion));
	T(cellMSFXDistortionGet, (fxp, &distortion));
	const CellMSFXSoftClipper clip = { 1.0f, 1.0f };
	T(cellMSFXSoftClipInit, (fxp, &clip, 8));
	T(cellMSFXSoftClipSet, (fxp, &clip, 7));
	T(cellMSFXRingModInit, (fxp, 440.0f, 1.0f));
	T(cellMSFXRingModSetFrequency, (fxp, 100.0f, 0));
	T(cellMSFXRingModSetAmplitude, (fxp, 0.5f, 0));
	T(cellMSFXRingModGetFrequency, (fxp, &fx0, 0));
	T(cellMSFXRingModGetAmplitude, (fxp, &fx0, 0));
	memset(low, 0, 4096);            /* a record with bands that the calls accept */
	T(cellMSFXCompressorInitCalc, (fxp, (CellMSFXCompressorInfo *)(void *)low));
	T(cellMSFXCompressorInitApply, (fxp, (CellMSFXCompressorInfo *)(void *)low));
	T(cellMSFXMultiCompressorInitCalc, (fxp, (CellMSFXCompressorInfo *)(void *)low, 2));
	T(cellMSFXMultiCompressorInitApply, (fxp, (CellMSFXCompressorInfo *)(void *)low, 2));
	T(cellMSFXMultiCompressorApplyAddInput, (fxp, 0, 1));
	T(cellMSFXMultiCompressorApplyResetInputs, (fxp, 0));
	const CellMSFXAuxSend sends = { 2, 2 };
	const float volumes[2] = { 1, 1 };
	T(cellMSFXAuxSendGetNeededMemorySize, (&sends));
	T(cellMSFXAuxSendInit, (fxp, low, &sends));
	T(cellMSFXAuxSendSet, (low, 0, 0, 0, 0, 1));
	T(cellMSFXAuxSendSetVolumes, (low, 0, volumes, 2));
	T(cellMSFXAuxReturnGetNeededMemorySize, (1));
	T(cellMSFXAuxReturnInit, (fxp, low, 1, CELL_MS_SUBBUS_1));
	T(cellMSFXAuxReturnSetThruMix, (fxp, 0, 1));
	munmap(low, room + 4096);

	T(cellMSStreamPlay, (s));
	T(cellMSCoreSetPause, (s, CELL_MS_PAUSED));
	T(cellMSCoreGetPause, (s));
	T(cellMSSystemSetPause, (CELL_MS_NOTPAUSED));
	T(cellMSSystemGetPause, ());
	T(cellMSSystemSetGlobalCallbackFunc, (more));
	T(cellMSSystemSetGlobalCallbackData, (pcm));
	T(cellMSSystemGetInfo, (&i0, &i1));
	T(cellMSSystemSignalSPU, ());
	T(cellMSSystemGenerateCallbacks, ());
	T(cellMSSystemGetCallbacksNeeded, ());
	T(cellMSSystemFreeCallbacksNeeded, ());
	T(cellMSCoreStop, (s, CELL_MS_STOP));
	T(cellMSCoreInit, (s));
	T(cellMSStreamClose, (s));
	/* a call that fails still says why, and the next good one clears that too */
	EXPECT(cellMSStreamSetInfo(77, &in) == -1 && cellMSSystemGetLastError() == CELL_MS_ERROR_INVAL);
	cellMSSystemGetPause();
	EXPECT(cellMSSystemGetLastError() == 0);
	cellMSSystemClose();
	/* streams without free routing: a stream may be given its one bus */
	const CellMSSystemConfig plain = { 8, 3, 0, 0 };
	EXPECT(cellMSSystemInitSPUThread(mem, &plain, 100) == 0);
	const int p = cellMSStreamOpen();
	EXPECT(cellMSStreamSetInfo(p, &in) == 0);
	T(cellMSStreamSetSub, (p, F));
	cellMSSystemClose();
	free(mem);
	printf("libmstream-lasterror: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
