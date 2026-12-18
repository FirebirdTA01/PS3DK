/* Host test of the equaliser curve calls (sdk/libmstream/ms_eq_api.c).  The expected
 * values are measured, except where the comment says ours. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <cell/mstream.h>

#include "ms_names.h"

static int last_error, failures, checks;
void ms_set_error(int err);
void ms_set_error(int err) { last_error = err; }

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
#define FAILS(call, code) do { last_error = 0; CHECK((call) == -1); CHECK(last_error == (code)); } while (0)
#define NEAR(a, b) CHECK(fabsf((a) - (b)) < 0.000005f)      /* y is in percent: 0.0005 % */

static float out[514];
static void clear(void) { for (int i = 0; i < 514; i++) out[i] = -77.0f; }
static int is_at(const CellEQSection *s, unsigned i, const char *tag, float x, float y)
{
	return !strcmp((const char *)s->xy[i].Tag, tag) && s->xy[i].x == x && fabsf(s->xy[i].y - y) < 1e-6f;
}

int main(void)
{
	static const struct { float hz; int band; } band[] = {
		{ -100, -1 }, { 0, 0 }, { 23.5f, 0 }, { 46, 0 }, { 46.875f, 1 }, { 100, 2 }, { 440, 9 }, { 1000, 21 },
		{ 12000, 256 }, { 23977, 511 }, { 24000, 512 }, { 24001, -1 }, { 1e9f, -1 }
	};
	for (unsigned i = 0; i < sizeof band / sizeof band[0]; i++) CHECK(cellMSEQGetFFTBand(band[i].hz) == band[i].band);
	CHECK(cellMSEQGetFFTBand(NAN) == -1);

	/* points: a guard behind the array must stay */
	CellEQPoint p[5] = { { "one", 0, 1 }, { "two", 3000, 0.25f }, { "two", 9000, 2 }, { "four", 24000, 0.5f }, { "guard", 7, 7 } };
	CellEQSection s = { CELL_MS_EQ_LINE, 4, p };
	CHECK(cellMSEQGetNumberOfPoints(&s) == 4);
	CHECK(cellMSEQGetPoint(&s, 0) == &p[0] && cellMSEQGetPoint(&s, 3) == &p[3]);
	last_error = 0; CHECK(!cellMSEQGetPoint(&s, -1)); CHECK(last_error == CELL_MS_ERROR_OUTOFRANGE);
	CHECK(!cellMSEQGetPoint(&s, 4));                                     /* ours: the measured call accepts it */
	FAILS(cellMSEQSetPoint(&s, 4, 1, 1), CELL_MS_ERROR_OUTOFRANGE);      /* ours, as above */
	FAILS(cellMSEQSetPoint(&s, -1, 1, 1), CELL_MS_ERROR_OUTOFRANGE);
	FAILS(cellMSEQOffsetPoint(&s, 4, 1, 1), CELL_MS_ERROR_OUTOFRANGE);
	CHECK(cellMSEQSetPoint(&s, 1, 2500, 0.3f) == 1); CHECK(is_at(&s, 1, "two", 2500, 0.3f));
	CHECK(cellMSEQSetPoint(&s, 1, 10000, 0.3f) == 1);
	CHECK(is_at(&s, 1, "two", 9000, 2) && is_at(&s, 2, "two", 10000, 0.3f));
	CHECK(cellMSEQSetPoint(&s, 1, 30000, -1) == 1);
	CHECK(is_at(&s, 1, "two", 10000, 0.3f) && is_at(&s, 2, "two", 24000, 0) && is_at(&s, 3, "four", 24000, 0.5f));
	CHECK(cellMSEQOffsetPoint(&s, 1, -27000, 2) == 1); CHECK(is_at(&s, 1, "two", 0, 2.3f));
	CHECK(cellMSEQOffsetPoint(&s, 1, -9000, -5) == 1); CHECK(is_at(&s, 1, "two", 0, 0));
	CHECK(cellMSEQSetTag(&s, (unsigned char *)"two", 4000, 0.5f) == 2);
	CHECK(is_at(&s, 0, "one", 0, 1) && is_at(&s, 1, "two", 4000, 0.5f) && is_at(&s, 2, "two", 4000, 0.5f) && is_at(&s, 3, "four", 24000, 0.5f));
	CHECK(cellMSEQSetTag(&s, (unsigned char *)"zzz", 1, 1) == 0);
	CHECK(cellMSEQOffsetTag(&s, (unsigned char *)"two", 100, 0.25f) == 2);
	CHECK(is_at(&s, 1, "two", 4100, 0.75f) && is_at(&s, 2, "two", 4100, 0.75f));
	CHECK(cellMSEQOffsetTag(&s, (unsigned char *)"two", 30000, 0) == 2);     /* past "four": sorted and clamped */
	CHECK(s.xy[0].x <= s.xy[1].x && s.xy[1].x <= s.xy[2].x && s.xy[2].x <= s.xy[3].x && s.xy[3].x == 24000);
	CHECK(cellMSEQSetTag(&s, (unsigned char *)"two", 4000, 0.5f) == 2);
	CHECK(cellMSEQSetTag(&s, (unsigned char *)"one", 5000, 1) == 1);         /* the first point moves past two others */
	CHECK(is_at(&s, 0, "two", 4000, 0.5f) && is_at(&s, 1, "two", 4000, 0.5f) && is_at(&s, 2, "one", 5000, 1) && s.xy[3].x == 24000);
	CHECK(!strcmp((const char *)p[4].Tag, "guard") && p[4].x == 7 && p[4].y == 7);

	/* curves, 0 to 1 and back; band i of the 512 */
	CellEQPoint u[3] = { { "a", 0, 0 }, { "b", 12000, 1 }, { "c", 24000, 0 } };
	CellEQSection c = { CELL_MS_EQ_CURVE, 3, u };
	clear(); CHECK(cellMSEQGet512Points(&c, out) == 0);
	NEAR(out[0], 0); NEAR(out[63], 0.001421f); NEAR(out[127], 0.004939f); NEAR(out[255], 0.01f); NEAR(out[287], 0.009643f); NEAR(out[447], 0.001508f);
	c.curveSwitch = CELL_MS_EQ_CUBIC;
	clear(); CHECK(cellMSEQGet512Points(&c, out) == 0);
	NEAR(out[127], 0.001221f); NEAR(out[255], 0.009883f); NEAR(out[287], 0.006789f); NEAR(out[447], 0.000164f);
	c.curveSwitch = CELL_MS_EQ_LINE;
	clear(); CHECK(cellMSEQGet512Points(&c, out) == 0);
	NEAR(out[0], 0.01f / 256); NEAR(out[127], 0.005f); NEAR(out[255], 0.01f); NEAR(out[511], 0);
	CHECK(out[512] == -77.0f);
	c.curveSwitch = 3; clear(); CHECK(cellMSEQGet512Points(&c, out) == -1); CHECK(out[0] == -77.0f);

	/* points inside the range: the other bands stay */
	CellEQPoint in[3] = { { "a", 1000, 1 }, { "b", 5000, 0 }, { "c", 20000, 1.5f } };
	CellEQSection n = { CELL_MS_EQ_LINE, 3, in };
	clear(); CHECK(cellMSEQGet512Points(&n, out) == 0);
	CHECK(out[20] == -77.0f && out[21] != -77.0f && out[426] != -77.0f && out[427] == -77.0f);
	n.curveSwitch = CELL_MS_EQ_CURVE;
	clear(); CHECK(cellMSEQGet512Points(&n, out) == 0);
	CHECK(out[20] == -77.0f && out[21] != -77.0f && out[425] != -77.0f && out[426] == -77.0f);
	NEAR(out[60], 0.005645f); NEAR(out[300], 0.009957f);
	n.nPoints = 1; clear(); CHECK(cellMSEQGet512Points(&n, out) == 0); CHECK(out[21] == -77.0f);
	n.nPoints = 0; CHECK(cellMSEQGet512Points(&n, out) == 0);
	CellEQPoint bad[2] = { { "a", 0, 1 }, { "b", 1e9f, 1 } };                /* ours: points that were not set through the calls */
	CellEQSection b = { CELL_MS_EQ_LINE, 2, bad };
	clear(); FAILS(cellMSEQGet512Points(&b, out), CELL_MS_ERROR_OUTOFRANGE); CHECK(out[0] == -77.0f);

	static CellEQMorphSection m;
	CellEQPoint flat[2] = { { "a", 0, 1 }, { "b", 24000, 1 } }, zero[2] = { { "a", 0, 0 }, { "b", 24000, 0 } };
	CellEQSection f = { CELL_MS_EQ_LINE, 2, flat }, z = { CELL_MS_EQ_LINE, 2, zero };
	CHECK(cellMSEQInitMorphEQ(&m, &f, &z) == 0);
	CHECK(cellMSEQGet512PointsMorphed(&m, 0, out) == 0); NEAR(out[100], 0.01f);
	CHECK(cellMSEQGet512PointsMorphed(&m, 0.25f, out) == 0); NEAR(out[511], 0.0075f);
	CHECK(cellMSEQGet512PointsMorphed(&m, 1, out) == 0); NEAR(out[0], 0);
	CHECK(cellMSEQGet512PointsMorphed(&m, -0.5f, out) == -1); CHECK(cellMSEQGet512PointsMorphed(&m, 1.5f, out) == -1);
	CHECK(cellMSEQGet512PointsMorphed(&m, NAN, out) == -1);

	printf("libmstream-eq: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
