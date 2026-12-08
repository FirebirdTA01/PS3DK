/*
 * hello-ppu-audio-out-devices - list the audio output devices.
 *
 * Read-only.  First the primary output: how many devices it has and each
 * one's port type, state, latency and sound modes.  Then, with the
 * avconf_ext module loaded, every output device the system knows (HDMI,
 * optical, a USB or Bluetooth headset, ...) through the multi-device
 * queries: cellAudioOutGetAvailableDeviceInfo lists them and
 * cellAudioOutGetDeviceInfo2 reads one by its device number.  The sample
 * changes no setting (no cellAudioOutSetDeviceMode, no registration).
 * The list includes devices the system knows but that are not connected
 * now (for example a paired Bluetooth headset); state tells them apart.
 * Last, a short two-note chime plays through a cellAudio port on the
 * primary output, so the listing ends with something to hear.
 *
 * Zero extra devices is a valid result.  Any failed query (a negative
 * count, an info call that fails, a device that reads back differently,
 * the module unload) is kept through cleanup and ends the run with
 * AOUTDEV EXIT error and status 1; otherwise AOUTDEV EXIT clean.  A chime
 * that cannot play (port, queue or timing failure) is a failure too.
 * Building with -DAOUTDEV_INJECT_FAULT=1..5 makes one query fail (see
 * fault()), as a control that such a failure cannot end clean.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/process.h>
#include <cell/sysmodule.h>
#include <cell/cell_audio_out.h>

#include "snd3_audio_out.h"  /* samples/audio/common: the shared cellAudio player */

SYS_PROCESS_PARAM(1001, 0x10000);

#define MAX_DEVICES 8

static void print_modes2(const CellAudioOutDeviceInfo2 *d)
{
	uint32_t n = d->availableModeCount;
	if (n > 16)
		n = 16;
	for (uint32_t m = 0; m < n; ++m)
		printf("AOUTDEV     mode %u: type=%u channels=%u fs=0x%04x\n", (unsigned)m,
		       (unsigned)d->availableModes[m].type, (unsigned)d->availableModes[m].channel,
		       (unsigned)d->availableModes[m].fs);
}

/* Fault controls: AOUTDEV_INJECT_FAULT=k replaces the result of query k
 * with an error (1 primary count, 2 primary info, 3 available-device list,
 * 4 read back by number, 5 module unload). */
#ifndef AOUTDEV_INJECT_FAULT
#define AOUTDEV_INJECT_FAULT 0
#endif
#define FAULT_RC ((int)0x8002b241)
static int fault(int which, int rc)
{
	return AOUTDEV_INJECT_FAULT == which ? FAULT_RC : rc;
}

/* The chime: C5 then E5, 0.25 s each with 10 ms fades, 50 ms apart, at a
 * quarter of full scale, rendered one 256-frame audio block at a time. */
#define CHIME_RATE   48000.0f
#define CHIME_TICKS  110u                 /* 110 x 256 frames = 0.59 s */
typedef struct { uint32_t frame; } chime_ctx;

static float chime_sample(uint32_t f)
{
	static const struct { uint32_t start, len; float hz; } notes[2] = {
		{ 0u, 12000u, 523.25f },          /* C5: 0.00 - 0.25 s */
		{ 14400u, 12000u, 659.26f },      /* E5: 0.30 - 0.55 s */
	};
	const uint32_t fade = 480u;           /* 10 ms */
	for (int i = 0; i < 2; ++i) {
		if (f < notes[i].start || f >= notes[i].start + notes[i].len)
			continue;
		const uint32_t t = f - notes[i].start;
		float g = 1.0f;
		if (t < fade)
			g = (float)t / (float)fade;
		else if (notes[i].len - t < fade)
			g = (float)(notes[i].len - t) / (float)fade;
		return 0.25f * g * sinf(6.2831853f * notes[i].hz * (float)t / CHIME_RATE);
	}
	return 0.0f;
}

static int render_chime(float *l, float *r, void *ctx)
{
	chime_ctx *c = (chime_ctx *)ctx;
	for (uint32_t i = 0; i < SND3_AO_FRAMES; ++i) {
		l[i] = r[i] = chime_sample(c->frame);
		++c->frame;
	}
	return 0;
}

int main(void)
{
	int failed = 0;
	printf("AOUTDEV start (fault control %d)\n", AOUTDEV_INJECT_FAULT);

	/* Primary output, single-device API. */
	int n = fault(1, cellAudioOutGetNumberOfDevice(CELL_AUDIO_OUT_PRIMARY));
	printf("AOUTDEV primary devices=%d\n", n);
	if (n < 0) {
		printf("AOUTDEV FAIL primary device count 0x%08x\n", (unsigned)n);
		failed = 1;
	}
	for (int i = 0; i < n && i < MAX_DEVICES; ++i) {
		CellAudioOutDeviceInfo info;
		memset(&info, 0, sizeof(info));
		int rc = fault(2, cellAudioOutGetDeviceInfo(CELL_AUDIO_OUT_PRIMARY, (uint32_t)i, &info));
		printf("AOUTDEV primary[%d] rc=0x%08x port=%u state=%u latency=%u modes=%u\n", i,
		       (unsigned)rc, (unsigned)info.portType, (unsigned)info.state,
		       (unsigned)info.latency, (unsigned)info.availableModeCount);
		if (rc != CELL_OK)
			failed = 1;
	}

	/* Every device, multi-device API. */
	int rc = cellSysmoduleLoadModule(CELL_SYSMODULE_AVCONF_EXT);
	printf("AOUTDEV load avconf_ext rc=0x%08x\n", (unsigned)rc);
	if (rc != CELL_OK) {
		printf("AOUTDEV EXIT error\n");
		return 1;
	}

	static CellAudioOutDeviceInfo2 devs[MAX_DEVICES];
	memset(devs, 0, sizeof(devs));
	int count = fault(3, cellAudioOutGetAvailableDeviceInfo(MAX_DEVICES, devs));
	printf("AOUTDEV available devices=%d\n", count);
	if (count < 0) {
		printf("AOUTDEV FAIL available-device list 0x%08x\n", (unsigned)count);
		failed = 1;
	}
	for (int i = 0; i < count && i < MAX_DEVICES; ++i) {
		const CellAudioOutDeviceInfo2 *d = &devs[i];
		char name[65];
		memcpy(name, d->name, 64);
		name[64] = '\0';
		printf("AOUTDEV   [%d] number=%u port=%u state=%u type=0x%llx id=0x%llx name=\"%s\" modes=%u\n",
		       i, (unsigned)d->deviceNumber, (unsigned)d->portType, (unsigned)d->state,
		       (unsigned long long)d->type, (unsigned long long)d->deviceId, name,
		       (unsigned)d->availableModeCount);
		print_modes2(d);

		/* The same device read back by its number. */
		CellAudioOutDeviceInfo2 one;
		memset(&one, 0, sizeof(one));
		int rc2 = fault(4, cellAudioOutGetDeviceInfo2(d->deviceNumber, 0, &one));
		int same = rc2 == CELL_OK && one.portType == d->portType;
		printf("AOUTDEV   [%d] by number rc=0x%08x port=%u modes=%u %s\n", i, (unsigned)rc2,
		       (unsigned)one.portType, (unsigned)one.availableModeCount, same ? "same" : "differs");
		if (!same)
			failed = 1;
	}

	rc = fault(5, cellSysmoduleUnloadModule(CELL_SYSMODULE_AVCONF_EXT));
	printf("AOUTDEV unload rc=0x%08x\n", (unsigned)rc);
	if (rc != CELL_OK)
		failed = 1;

	/* The chime through a cellAudio port on the primary output. */
	{
		snd3_audio_out_t out;
		chime_ctx cc = { 0u };
		int orc = snd3_audio_out_open(&out);
		int prc = orc == 0 ? snd3_audio_out_play(&out, CHIME_TICKS, render_chime, &cc) : -1;
		int crc = snd3_audio_out_close(&out);
		printf("AOUTDEV chime open=%d play=%d close=%d frames=%u\n", orc, prc, crc,
		       (unsigned)cc.frame);
		if (orc != 0 || prc != 0 || crc != 0)
			failed = 1;
	}
	printf("AOUTDEV EXIT %s\n", failed ? "error" : "clean");
	return failed ? 1 : 0;
}
