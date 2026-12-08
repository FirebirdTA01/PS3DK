/* Host tests for the libmstream core (sdk/libmstream/ms_core.c): sizing, layout,
 * stream numbering and status, buffer consumption and the callback queue.
 * Prints one line per check and "libmstream-core: N passed / M failed". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../sdk/libmstream/ms_core.h"

static int pass, failn;
#define CHECK(name, cond) do { if (cond) { pass++; printf("  PASS %s\n", name); } \
	else { failn++; printf("  FAIL %s\n", name); } } while (0)

static int ncb, last_stream, last_type, last_size;
static const void *last_buf;
static void *last_user;
static void cb(int s, void *user, int type, void *buf, int size)
{
	ncb++; last_stream = s; last_user = user; last_type = type; last_buf = buf; last_size = size;
}

int main(void)
{
	/* sizing: the platform's published sizes for valid configs */
	static const struct { int ch, sub, dsp, fl; int32_t size; } rows[] = {
		{1, 8, 2, 0, 727027}, {2, 8, 2, 0, 730557}, {32, 8, 2, 0, 836457}, {512, 8, 2, 0, 2530857},
		{32, 1, 2, 0, 355753}, {32, 31, 2, 0, 2415913}, {32, 0, 2, 0, 287081},
		{32, 8, 0, 0, 811497}, {32, 8, 7, 0, 898857}, {32, 8, 2, 1, 837129}, {32, 8, 2, 2, 1098601},
		{32, 8, 2, 3, 1099273}, {8, 1, 0, 0, 246073},
	};
	int ok = 1;
	for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
		ms_config c = { rows[i].ch, rows[i].sub, rows[i].dsp, rows[i].fl };
		if (ms_needed_size(&c, 0) != rows[i].size) { ok = 0; printf("    row %u: %d\n", i, ms_needed_size(&c, 0)); }
	}
	CHECK("sizing matches every measured row", ok);
	const char *why = 0;
	ms_config bad = { 0, 8, 2, 0 };
	CHECK("0 streams refused as 'max streams'", ms_needed_size(&bad, &why) == -1 && why && !strcmp(why, "max streams"));
	bad = (ms_config){ 32, 32, 2, 0 };
	CHECK("32 subs refused as 'max subs'", ms_needed_size(&bad, &why) == -1 && !strcmp(why, "max subs"));
	bad = (ms_config){ 32, 8, 8, 0 };
	CHECK("8 dsp pages refused as 'dsp page size'", ms_needed_size(&bad, &why) == -1 && !strcmp(why, "dsp page size"));

	/* layout fits for every valid stream count at the smallest other settings */
	int fits = 1;
	for (int ch = 1; ch <= MS_MAX_STREAMS; ch++) {
		ms_config c = { ch, 0, 0, 0 };
		int32_t n = ms_needed_size(&c, 0);
		void *m = malloc((size_t)n);
		ms_system s;
		if (ms_system_init(&s, m, &c) != 0) { fits = 0; printf("    no fit at %d streams\n", ch); }
		free(m);
	}
	CHECK("layout fits in the published size for 1..512 streams", fits);

	ms_config c = { 8, 1, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&c, 0));
	ms_system sys;
	CHECK("init", ms_system_init(&sys, mem, &c) == 0 && sys.memory == mem);
	int fr, us;
	ms_stream_counts(&sys, &fr, &us);
	CHECK("8 free 0 used after init", fr == 8 && us == 0);

	int s0 = ms_stream_open(&sys), s1 = ms_stream_open(&sys);
	ms_stream_counts(&sys, &fr, &us);
	CHECK("first streams are 0 then 1", s0 == 0 && s1 == 1);
	CHECK("6 free 2 used", fr == 6 && us == 2);
	CHECK("status OFF (0) after open", ms_stream_status(&sys, s0) == MS_ST_OFF);
	ms_stream_close(&sys, s0);
	CHECK("a closed number is handed out again first", ms_stream_open(&sys) == 0);

	static uint8_t a[8192], b[8192];
	ms_stream *st = &sys.streams[s0];
	st->buf[0] = a; st->size[0] = sizeof a; st->buf[1] = b; st->size[1] = sizeof b;
	st->callback = cb; st->user = (void *)0x1234;
	ms_stream_play(&sys, s0);
	CHECK("status ON|PENDING (17) after play", ms_stream_status(&sys, s0) == 17);
	ms_stream_mixed(&sys, s0);
	CHECK("status ON (1) once mixed", ms_stream_status(&sys, s0) == MS_ST_ON);

	for (int t = 0; t < 7; t++) ms_stream_consume(&sys, s0, 1024);
	CHECK("no event before the buffer ends", sys.event_tail == sys.event_head);
	ms_stream_consume(&sys, s0, 1024);
	CHECK("one event at the buffer end, not yet delivered", sys.event_tail - sys.event_head == 1 && ncb == 0);
	CHECK("the stream moved to the queued buffer", st->buf[0] == b && st->offset == 0);
	CHECK("delivery runs it once", ms_events_deliver(&sys) == 1 && ncb == 1);
	CHECK("MOREDATA with the finished buffer, its size and the user data",
	      last_stream == s0 && last_type == MS_CB_MOREDATA && last_buf == a && last_size == 8192 && last_user == (void *)0x1234);
	CHECK("a consume spanning a buffer end splits correctly", ms_stream_consume(&sys, s0, 9000) == 8192);

	ms_events_deliver(&sys);   /* events queued before the close (whether they survive a close is unmeasured) */
	ncb = 0;
	ms_stream_close(&sys, s0);
	ms_events_deliver(&sys);
	CHECK("an explicit close raises no callback", ncb == 0 && ms_stream_status(&sys, s0) == MS_ST_CLOSED);

	/* AUTOCLOSE with nothing queued: one CLOSESTREAM (size 0, no MOREDATA), then closed (measured) */
	int s2 = ms_stream_open(&sys);
	ms_stream *a2 = &sys.streams[s2];
	a2->buf[0] = a; a2->size[0] = 4096; a2->flags = MS_STREAM_AUTOCLOSE;
	a2->callback = cb; a2->user = 0;
	ms_stream_play(&sys, s2);
	ncb = 0;
	ms_stream_consume(&sys, s2, 4096);
	ms_events_deliver(&sys);
	CHECK("AUTOCLOSE end: one CLOSESTREAM with size 0 and no MOREDATA",
	      ncb == 1 && last_type == MS_CB_CLOSESTREAM && last_size == 0 && last_stream == s2);
	CHECK("AUTOCLOSE end: the stream is closed and its number free again",
	      ms_stream_status(&sys, s2) == MS_ST_CLOSED && ms_stream_open(&sys) == s2);

	free(mem);
	printf("libmstream-core: %d passed / %d failed\n", pass, failn);
	return failn != 0;
}
