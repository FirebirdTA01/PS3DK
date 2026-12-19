/* Host test of libmstream's stream record calls (sdk/libmstream/ms_api.c), all rules measured. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/cell_audio_out.h>
#include <cell/mstream.h>

#include "ms_core.h"

extern ms_system ms_sys;
extern int ms_sys_live;
static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int cellAudioOutGetState(uint32_t a, uint32_t b, CellAudioOutState *c) { (void)a; (void)b; (void)c; return -1; }

static CellMSInfo got;
static int is(int rc, const void *first, unsigned first_size, const void *second, unsigned second_size, int pitch)
{
	memset(&got, 0x55, sizeof got);
	return cellMSStreamGetInfo(0, &got) == rc && got.FirstBuffer == first && got.FirstBufferSize == first_size && got.SecondBuffer == second &&
	       got.SecondBufferSize == second_size && got.Pitch == pitch && got.numChannels == 1 && got.inputType == CELL_MS_16BIT_BIG;
}

int main(void)
{
	static unsigned char a[8192], b[8192], c[8192];
	const ms_config mc = { 2, 1, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	CellMSInfo f, g;
	memset(&f, 0, sizeof f);
	f.SubBusGroup = CELL_MS_SUBBUS_1; f.FirstBuffer = a; f.FirstBufferSize = 2048; f.Pitch = 44100; f.numChannels = 1; f.inputType = CELL_MS_16BIT_BIG;
	CHECK(ms_system_init(&ms_sys, mem, &mc) == 0);
	ms_sys_live = 1;

	CHECK(cellMSStreamOpen() == 0 && is(0, 0, 0, 0, 0, 48000) && got.SubBusGroup == 0 && got.flags == 0);
	g = f; g.numChannels = 0;                  /* a refused record does not count */
	CHECK(cellMSStreamSetInfo(0, &g) == -1 && cellMSSystemGetLastError() == CELL_MS_ERROR_INVAL && is(0, 0, 0, 0, 0, 48000));
	cellMSStreamSetFirstRead(0, c, 800); CHECK(is(0, c, 800, 0, 0, 48000));
	CHECK(cellMSStreamSetInfo(0, &f) == 0 && is(0, a, 2048, 0, 0, 44100) && got.SubBusGroup == 1);
	g = f; g.Pitch = 24000; g.SecondBuffer = b; g.SecondBufferSize = 100; g.flags = CELL_MS_STREAM_AUTOCLOSE; g.SubBusGroup = CELL_MS_MASTER_BUS;
	CHECK(cellMSStreamSetInfo(0, &g) == -1 && cellMSSystemGetLastError() == CELL_MS_ERROR_BADMODE);   /* the second changes nothing */
	CHECK(is(0, a, 2048, 0, 0, 44100) && got.SubBusGroup == 1 && got.flags == 0 && ms_sys.streams[0].route_dry[1] == 1.0f);

	/* GetInfo shows the stream as it is */
	cellMSStreamSetSecondRead(0, c, 600); cellMSStreamSetPitch(0, 48000); CHECK(is(0, a, 2048, c, 600, 48000));
	cellMSStreamPlay(0); CHECK(is(1, a, 2048, c, 600, 48000));
	ms_stream_consume(&ms_sys, 0, 2048); CHECK(is(1, c, 600, a, 2048, 48000));
	CHECK(cellMSStreamSetInfo(0, &g) == -1 && is(1, c, 600, a, 2048, 48000));
	ms_stream_finish(&ms_sys, 0); CHECK(is(0, c, 600, a, 2048, 48000) && cellMSStreamSetInfo(0, &g) == -1);

	/* a new life of the number takes a record again */
	cellMSStreamClose(0);
	CHECK(cellMSStreamOpen() == 0 && is(0, 0, 0, 0, 0, 48000) && cellMSStreamSetInfo(0, &g) == 0 && is(0, a, 2048, b, 100, 24000));
	CHECK(got.flags == CELL_MS_STREAM_AUTOCLOSE && cellMSStreamGetInfo(1, &got) == -1);
	free(mem);
	printf("libmstream-stream: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
