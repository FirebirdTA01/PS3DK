/* Host test for libmstream batch 2 per-stream routing (ms_route_api.c), against
 * the core's stream table.  Built and run by tests/sdk/libmstream-route-test.sh. */
#include <cell/mstream.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ms_core.h"

/* the system state ms_api.c normally owns */
ms_system ms_sys;
int ms_sys_live;
static int last_error;
void ms_set_error(int err) { last_error = err; }

static int failures, checks;
#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		++checks;                                                                                                      \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
		}                                                                                                              \
	} while (0)

static void *mem;

/* A fresh system with `streams` streams, `subs` sub-buses and `flags`; returns an
 * open stream on `bus` (as cellMSStreamSetInfo leaves it). */
static int fresh(int flags, int subs, int bus)
{
	free(mem);
	ms_config c = {8, subs, 0, flags};
	mem = malloc((size_t)ms_needed_size(&c, 0) + 64);
	if (ms_system_init(&ms_sys, mem, &c) != 0)
		return -100;
	ms_sys_live = 1;
	last_error = 0;
	int s = ms_stream_open(&ms_sys);
	ms_sys.streams[s].subbus = bus;
	ms_stream_route_reset(&ms_sys.streams[s], bus, subs);
	return s;
}

#define SUB(n) (CELL_MS_BUS_FLAG | (n))

int main(void)
{
	/* -- routable mode (P5) -- */
	int a = fresh(CELL_MS_ROUTABLE_STREAMS_FLAG, 8, CELL_MS_MASTER_BUS);
	CHECK(a == 0, "stream 0");
	CHECK(cellMSStreamGetRouting(a, CELL_MS_MASTER_BUS) == 1.0f && cellMSStreamGetRouting(a, SUB(1)) == 0.0f,
	      "after SetInfo: gain 1 on its own bus only");
	CHECK(cellMSStreamGetRoutingMask(a) == 0x1, "initial mask 0x1 (master)");
	CHECK(cellMSStreamSetRouting(a, SUB(1), 0.5f) == 0, "SetRouting sub1 0.5");
	float d = -7, w = -7;
	CHECK(cellMSStreamGetRoutingWetDry(a, SUB(1), &d, &w) == 0 && d == 0.5f && w == 0.5f, "SetRouting sets dry and wet");
	CHECK(cellMSStreamGetRouting(a, SUB(1)) == 0.5f && cellMSStreamGetRoutingMask(a) == 0x3, "GetRouting = dry; mask 0x3");
	CHECK(cellMSStreamSetRoutingDry(a, SUB(1), 0.75f) == 0, "SetRoutingDry");
	cellMSStreamGetRoutingWetDry(a, SUB(1), &d, &w);
	CHECK(d == 0.75f && w == 0.5f, "dry only (%g/%g)", (double)d, (double)w);
	CHECK(cellMSStreamSetRoutingWet(a, SUB(1), 0.25f) == 0, "SetRoutingWet");
	cellMSStreamGetRoutingWetDry(a, SUB(1), &d, &w);
	CHECK(d == 0.75f && w == 0.25f && cellMSStreamGetRouting(a, SUB(1)) == 0.75f, "wet only; GetRouting stays the dry gain");
	CHECK(cellMSStreamSetRouting(a, SUB(2), 1.0f) == 0 && cellMSStreamGetRoutingMask(a) == 0x7, "sub2: mask 0x7");
	CHECK(cellMSStreamGetRouting(a, CELL_MS_MASTER_BUS) == 1.0f, "master route untouched by sub routes");
	CHECK(cellMSStreamSetRoutingWet(a, SUB(5), 0.5f) == 0 && cellMSStreamGetRoutingMask(a) == 0x27,
	      "a wet-only route is in the mask too (measured)");
	CHECK(cellMSStreamSetRoutingWet(a, SUB(5), 0.0f) == 0 && cellMSStreamGetRoutingMask(a) == 0x7, "a gain of 0 is not");
	CHECK(cellMSStreamSetRouting(a, SUB(8), 1.0f) == 0, "the last configured sub-bus (8 of 8) is valid");
	CHECK(cellMSStreamSetRouting(a, SUB(1), -1.0f) == 0 && cellMSStreamGetRouting(a, SUB(1)) == -1.0f, "gains stored as given (-1)");
	CHECK(cellMSStreamSetRouting(a, SUB(1), 4.0f) == 0 && cellMSStreamGetRouting(a, SUB(1)) == 4.0f, "gains stored as given (4)");

	/* refusals that the measured library turns into asserts: ours report INVAL */
	last_error = 0;
	CHECK(cellMSStreamSetRouting(a, SUB(9), 1.0f) == -1 && last_error == CELL_MS_ERROR_INVAL, "sub-bus 9 of 8 refused");
	last_error = 0;
	CHECK(cellMSStreamSetRouting(a, 99, 1.0f) == -1 && last_error == CELL_MS_ERROR_INVAL, "a bus number without the flag");
	last_error = 0;
	CHECK(cellMSStreamSetRouting(77, SUB(1), 1.0f) == -1 && last_error == CELL_MS_ERROR_INVAL, "an invalid stream");
	last_error = 0;
	CHECK(cellMSStreamGetRouting(a, 99) == 0.0f && last_error == CELL_MS_ERROR_INVAL, "GetRouting with a bad bus");
	last_error = 0;
	CHECK(cellMSStreamGetRoutingWetDry(a, SUB(30), &d, &w) == -1 && last_error == CELL_MS_ERROR_INVAL, "WetDry, bad bus");

	/* the 8-channel forms and SetSub are refused in this mode */
	float g8[8] = {1, 1, 1, 1, 1, 1, 1, 1};
	last_error = 0;
	CHECK(cellMSStreamSetRouting8(a, SUB(3), g8) == -1 && last_error == CELL_MS_ERROR_BADMODE, "SetRouting8 BADMODE");
	CHECK(cellMSStreamSetRoutingDry8(a, SUB(3), g8) == -1 && cellMSStreamSetRoutingWet8(a, SUB(3), g8) == -1,
	      "Dry8/Wet8 refused");
	CHECK(cellMSStreamGetRouting(a, SUB(3)) == 0.0f, "nothing stored by a refused 8-channel call");
	last_error = 0;
	CHECK(cellMSStreamSetSub(a, SUB(4)) == -1 && last_error == CELL_MS_ERROR_BADMODE, "SetSub BADMODE when routable");

	/* clearing */
	cellMSStreamSetRouting(a, SUB(1), 0.5f);
	cellMSStreamClearRouting(a, CELL_MS_WET);
	cellMSStreamGetRoutingWetDry(a, SUB(1), &d, &w);
	CHECK(w == 0.0f && d == 0.5f && cellMSStreamGetRoutingMask(a) != 0, "Clear WET: wet gains 0, dry and mask kept");
	cellMSStreamClearRouting(a, CELL_MS_DRY);
	CHECK(cellMSStreamGetRouting(a, SUB(1)) == 0.0f && cellMSStreamGetRouting(a, CELL_MS_MASTER_BUS) == 0.0f &&
	          cellMSStreamGetRoutingMask(a) == 0,
	      "Clear DRY: every dry route including master, mask 0");
	cellMSStreamSetRouting(a, SUB(1), 0.5f);
	cellMSStreamClearRouting(a, CELL_MS_DRY);
	CHECK(cellMSStreamGetRoutingMask(a) == 0x2, "Clear DRY: a wet route stays in the mask (measured)");
	cellMSStreamClearRouting(a, CELL_MS_WET_AND_DRY);
	cellMSStreamGetRoutingWetDry(a, SUB(1), &d, &w);
	CHECK(d == 0.0f && w == 0.0f && cellMSStreamGetRoutingMask(a) == 0, "Clear both");

	/* measured: a stream of a frequency bus (master, bus 1) cannot feed a time bus (bus 3), nor the reverse */
	ms_sys.time_buses = 1u << 3;
	last_error = 0;
	CHECK(cellMSStreamSetRouting(a, SUB(3), 0.5f) == -1 && last_error == CELL_MS_ERROR_BUSMISMATCH, "SetRouting to the other domain");
	CHECK(cellMSStreamSetRoutingDry(a, SUB(3), 0.5f) == -1 && cellMSStreamSetRoutingWet(a, SUB(3), 0.5f) == -1 && cellMSStreamGetRoutingMask(a) == 0,
	      "Dry and Wet too, also with no routes left");
	CHECK(cellMSStreamSetRouting(a, SUB(1), 0.5f) == 0, "the same domain");
	ms_sys.streams[a].subbus = SUB(3);
	CHECK(cellMSStreamSetRouting(a, SUB(3), 0.5f) == 0 && cellMSStreamSetRouting(a, CELL_MS_MASTER_BUS, 0.5f) == -1, "a stream of a time bus");
	ms_sys.streams[a].subbus = CELL_MS_MASTER_BUS;
	ms_sys.time_buses = 0;
	cellMSStreamClearRouting(a, CELL_MS_WET_AND_DRY);

	/* wet-in gains */
	float wig[8] = {1, 0.5f, 0.25f, 0, 0, 0, 0, 0};
	last_error = 0;
	cellMSStreamSetWetInGains(a, wig);
	CHECK(last_error == 0 && ms_sys.streams[a].wet_in_gains[1] == 0.5f, "SetWetInGains stores the eight gains");
	cellMSStreamSetWetInGains(a, NULL);
	CHECK(last_error == CELL_MS_ERROR_INVAL, "SetWetInGains(NULL) refused");

	/* a stream on a sub-bus starts with that bus */
	int b = ms_stream_open(&ms_sys);
	ms_sys.streams[b].subbus = SUB(1);
	ms_stream_route_reset(&ms_sys.streams[b], SUB(1), 8);
	CHECK(cellMSStreamGetRouting(b, SUB(1)) == 1.0f && cellMSStreamGetRoutingMask(b) == 0x2, "stream on sub1: mask 0x2");

	/* -- non-routable mode (P5b) -- */
	a = fresh(0, 8, CELL_MS_MASTER_BUS);
	last_error = 0;
	CHECK(cellMSStreamSetRouting(a, SUB(1), 0.5f) == -1 && last_error == CELL_MS_ERROR_BADMODE, "SetRouting BADMODE");
	CHECK(cellMSStreamSetRoutingDry(a, SUB(1), 0.5f) == -1 && cellMSStreamSetRoutingWet(a, SUB(1), 0.5f) == -1,
	      "Dry/Wet BADMODE");
	CHECK(cellMSStreamGetRoutingMask(a) == 0x1 && cellMSStreamGetRouting(a, SUB(1)) == 0.0f, "nothing stored");
	CHECK(cellMSStreamSetRouting8(a, SUB(1), g8) == -1, "SetRouting8 refused here too");
	CHECK(cellMSStreamSetSub(a, SUB(4)) == 0, "SetSub");
	CHECK(cellMSStreamGetRoutingMask(a) == 0x10 && cellMSStreamGetRouting(a, SUB(4)) == 1.0f, "SetSub: only sub4, gain 1");
	CHECK(cellMSStreamGetRouting(a, CELL_MS_MASTER_BUS) == 0.0f && ms_sys.streams[a].subbus == SUB(4),
	      "the stream left the master bus");
	cellMSStreamClearRouting(a, CELL_MS_WET_AND_DRY);
	CHECK(cellMSStreamGetRoutingMask(a) == 0x10, "ClearRouting does nothing without the flag");
	last_error = 0;
	CHECK(cellMSStreamSetSub(a, SUB(9)) == -1 && last_error == CELL_MS_ERROR_INVAL, "SetSub to a missing bus");
	/* measured: nor can SetSub take a stream to a bus of the other kind, either way; nothing is stored */
	ms_sys.time_buses = 1u << 3;
	last_error = 0;
	CHECK(cellMSStreamSetSub(a, SUB(3)) == -1 && last_error == CELL_MS_ERROR_BUSMISMATCH, "SetSub to the other domain");
	CHECK(ms_sys.streams[a].subbus == SUB(4) && cellMSStreamGetRoutingMask(a) == 0x10, "the stream stays on sub4");
	CHECK(cellMSStreamSetSub(a, SUB(1)) == 0 && cellMSStreamSetSub(a, CELL_MS_MASTER_BUS) == 0, "SetSub in the same domain");
	ms_sys.streams[a].subbus = SUB(3);
	CHECK(cellMSStreamSetSub(a, SUB(3)) == 0 && cellMSStreamSetSub(a, CELL_MS_MASTER_BUS) == -1, "SetSub of a stream of a time bus");
	ms_sys.time_buses = 0;

	/* -- envelopes (P7) -- */
	{
		int e = fresh(0, 2, CELL_MS_MASTER_BUS);
		CHECK(cellMSStreamGetCurrentEnv(e) == 1.0f, "no envelope: GetCurrentEnv 1");
		CellMSEnvelope env;
		memset(&env, 0, sizeof env);
		env.Point[0].X = 0; env.Point[0].Y = 0.0f;
		env.Point[1].X = 100; env.Point[1].Y = 1.0f;
		env.Point[2].X = 300; env.Point[2].Y = 0.5f;
		env.NumPoints = 3; env.LoopStart = CELL_MS_ENVELOPE_NO_LOOP; env.Type = CELL_MS_ENVELOPE_LIN;
		CHECK(cellMSEnvSetup(e, &env) == 0 && ms_sys.streams[e].env_on && ms_sys.streams[e].env_x[1] == 4800,
		      "EnvSetup stores the points in output frames");
		CHECK(cellMSStreamGetEnvBypass(e) == CELL_MS_NOTBYPASSED, "EnvBypass off after setup");
		cellMSStreamSetEnvBypass(e, CELL_MS_BYPASSED);
		CHECK(cellMSStreamGetEnvBypass(e) == CELL_MS_BYPASSED, "SetEnvBypass");
		CellMSEnvelope b;
		const char *what[] = {"0 points", "34 points", "X not increasing", "loop past the end", "type 2"};
		for (int k = 0; k < 5; k++) {
			b = env;
			if (k == 0) b.NumPoints = 0;
			if (k == 1) {   /* 33 valid, increasing points: only the count is wrong */
				for (int i = 0; i < CELL_MS_ENVELOPE_MAX_POINTS; i++) { b.Point[i].X = (unsigned)i * 10u; b.Point[i].Y = 0.5f; }
				b.NumPoints = 34;
			}
			if (k == 2) b.Point[2].X = 50;
			if (k == 3) b.LoopStart = 3;
			if (k == 4) b.Type = 2;
			last_error = 0;
			CHECK(cellMSEnvSetup(e, &b) == -1 && last_error == CELL_MS_ERROR_INVALIDENV, "EnvSetup refuses %s", what[k]);
		}
		b = env; b.Point[1].Y = 1.5f; b.Point[0].X = 20;
		CHECK(cellMSEnvSetup(e, &b) == 0, "Y above 1 and a late first point are accepted");
		b = env; b.LoopStart = 2;
		CHECK(cellMSEnvSetup(e, &b) == 0 && ms_sys.streams[e].env_loop == 2, "a loop at the last point is valid");
		b = env;
		for (int i = 0; i < CELL_MS_ENVELOPE_MAX_POINTS; i++) { b.Point[i].X = (unsigned)i * 10u; b.Point[i].Y = 0.5f; }
		b.NumPoints = CELL_MS_ENVELOPE_MAX_POINTS;
		CHECK(cellMSEnvSetup(e, &b) == 0 && ms_sys.streams[e].env_points == 33, "33 points are accepted");
		last_error = 0;
		CHECK(cellMSEnvSetup(77, &env) == -1 && last_error == CELL_MS_ERROR_INVAL, "EnvSetup: invalid stream");
		last_error = 0;
		CHECK(cellMSEnvSetup(e, NULL) == -1 && last_error == CELL_MS_ERROR_INVAL, "EnvSetup: NULL envelope");
	}

	/* -- priority API (P8) -- */
	{
		int p = fresh(0, 2, CELL_MS_MASTER_BUS);
		CHECK(cellMSStreamGetPriorityLevel(p) == -1.0f && cellMSStreamGetPriorityBank(p) == 0, "prio defaults: level OFF, bank 0");
		CHECK(cellMSStreamGetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_3) == 1e7f &&
		          cellMSStreamGetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_3) == CELL_MS_PRIORITY_UNLIMITED,
		      "bank defaults: threshold max, unlimited");
		CHECK(cellMSStreamSetPriorityLevel(p, 2.5f) == 0 && cellMSStreamGetPriorityLevel(p) == 2.5f, "SetPriorityLevel");
		CHECK(cellMSStreamSetPriorityLevel(p, -5.0f) == 0, "a negative level is accepted");
		CHECK(cellMSStreamSetPriorityBank(p, CELL_MS_PRIORITY_BANK_31) == 0 && cellMSStreamGetPriorityBank(p) == 31, "bank 31");
		last_error = 0;
		CHECK(cellMSStreamSetPriorityBank(p, (CELL_MS_PRIORITY_BANKS)32) == -1 && last_error == CELL_MS_ERROR_INVAL &&
		          cellMSStreamGetPriorityBank(p) == 31, "bank 32 refused, bank unchanged");
		CHECK(cellMSStreamSetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_1, 0) == 0 &&
		          cellMSStreamSetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_1, 512) == 0, "limits 0 and 512 accepted");
		last_error = 0;
		CHECK(cellMSStreamSetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_1, 513) == -1 && last_error == CELL_MS_ERROR_INVAL &&
		          cellMSStreamGetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_1) == 512, "limit 513 refused, unchanged");
		last_error = 0;
		CHECK(cellMSStreamSetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_1, -1) == -1 && last_error == CELL_MS_ERROR_INVAL, "limit -1 refused");
		CHECK(cellMSStreamSetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_1, 0.0f) == 0 &&
		          cellMSStreamSetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_1, 1e7f) == 0, "thresholds 0 and max accepted");
		last_error = 0;
		CHECK(cellMSStreamSetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_1, -2.0f) == -1 && last_error == CELL_MS_ERROR_INVAL,
		      "threshold -2 refused");
		last_error = 0;
		CHECK(cellMSStreamSetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_1, 2e7f) == -1 && last_error == CELL_MS_ERROR_INVAL &&
		          cellMSStreamGetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_1) == 1e7f, "threshold 2e7 refused, unchanged");
	}

	/* -- before the system is up -- */
	ms_sys_live = 0;
	last_error = 0;
	CHECK(cellMSStreamSetRouting(a, SUB(1), 1.0f) == -1 && last_error == CELL_MS_ERROR_WRONGSTATE, "not initialised");

	free(mem);
	printf("libmstream route host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
