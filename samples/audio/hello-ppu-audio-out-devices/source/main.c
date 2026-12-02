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
 * Ends with AOUTDEV EXIT clean.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/process.h>
#include <cell/sysmodule.h>
#include <cell/cell_audio_out.h>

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

int main(void)
{
	printf("AOUTDEV start\n");

	/* Primary output, single-device API. */
	int n = cellAudioOutGetNumberOfDevice(CELL_AUDIO_OUT_PRIMARY);
	printf("AOUTDEV primary devices=%d\n", n);
	for (int i = 0; i < n && i < MAX_DEVICES; ++i) {
		CellAudioOutDeviceInfo info;
		memset(&info, 0, sizeof(info));
		int rc = cellAudioOutGetDeviceInfo(CELL_AUDIO_OUT_PRIMARY, (uint32_t)i, &info);
		printf("AOUTDEV primary[%d] rc=0x%08x port=%u state=%u latency=%u modes=%u\n", i,
		       (unsigned)rc, (unsigned)info.portType, (unsigned)info.state,
		       (unsigned)info.latency, (unsigned)info.availableModeCount);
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
	int count = cellAudioOutGetAvailableDeviceInfo(MAX_DEVICES, devs);
	printf("AOUTDEV available devices=%d\n", count);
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
		int rc2 = cellAudioOutGetDeviceInfo2(d->deviceNumber, 0, &one);
		printf("AOUTDEV   [%d] by number rc=0x%08x port=%u modes=%u %s\n", i, (unsigned)rc2,
		       (unsigned)one.portType, (unsigned)one.availableModeCount,
		       (rc2 == CELL_OK && one.portType == d->portType) ? "same" : "differs");
	}

	rc = cellSysmoduleUnloadModule(CELL_SYSMODULE_AVCONF_EXT);
	printf("AOUTDEV unload rc=0x%08x\n", (unsigned)rc);
	printf("AOUTDEV EXIT %s\n", rc == CELL_OK ? "clean" : "error");
	return rc == CELL_OK ? 0 : 1;
}
