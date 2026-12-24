/* libmstream: equaliser curves (batch 3).  See docs/sdk/libmstream.md.
 *
 * A curve is a list of points (frequency in Hz, gain in percent) sorted by
 * frequency; the mixer takes it as 512 factors, one for each band of 46.875 Hz.  The shapes, the clamping and the return values are measured. */
#include <math.h>
#include <string.h>

#include <cell/mstream.h>

#include "ms_names.h"

void ms_set_error(int err);

#define BANDS      512
#define BAND_HZ    46.875f
#define MAX_HZ     24000.0f
#define GAIN_SCALE 0.01f     /* percent to a factor */

static int fail(int err)
{
	ms_set_error(err);
	return -1;
}

int cellMSEQGetFFTBand(float hz)
{
	ms_set_error(0);
	return hz >= 0.0f && hz <= MAX_HZ ? (int)(hz / BAND_HZ) : -1;
}

/* Puts the point back into frequency order after a change. */
static void place(CellEQPoint *p, int n, int i)
{
	CellEQPoint moved = p[i];
	for (; i > 0 && p[i - 1].x > moved.x; i--) p[i] = p[i - 1];
	for (; i + 1 < n && p[i + 1].x < moved.x; i++) p[i] = p[i + 1];
	p[i] = moved;
}

static void set_point(CellEQSection *s, int i, float x, float y)
{
	CellEQPoint *p = &s->xy[i];
	p->x = x > 0.0f ? (x < MAX_HZ ? x : MAX_HZ) : 0.0f;
	p->y = y > 0.0f ? y : 0.0f;
	place(s->xy, (int)s->nPoints, i);
}

static int valid(const CellEQSection *s, int index)
{
	if (!s || !s->xy) { ms_set_error(CELL_MS_ERROR_INVAL); return 0; }
	if (index < 0 || (unsigned)index >= s->nPoints) { ms_set_error(CELL_MS_ERROR_OUTOFRANGE); return 0; }
	return 1;
}

int cellMSEQSetPoint(CellEQSection *section, int index, float x, float y)
{
	ms_set_error(0);
	if (!valid(section, index)) return -1;
	set_point(section, index, x, y);
	return index;
}

int cellMSEQOffsetPoint(CellEQSection *section, int index, float offX, float offY)
{
	ms_set_error(0);
	if (!valid(section, index)) return -1;
	set_point(section, index, section->xy[index].x + offX, section->xy[index].y + offY);
	return index;
}

CellEQPoint *cellMSEQGetPoint(CellEQSection *section, int index)
{
	ms_set_error(0);
	return valid(section, index) ? &section->xy[index] : 0;
}

int cellMSEQGetNumberOfPoints(CellEQSection *section)
{
	ms_set_error(0);
	return section ? (int)section->nPoints : fail(CELL_MS_ERROR_INVAL);
}

/* Changes every point that has the tag, each one once: all changes first, then the order. */
static int tagged(CellEQSection *s, const unsigned char *tag, float x, float y, int offset)
{
	int n = 0;
	if (!s || !s->xy || !tag) return fail(CELL_MS_ERROR_INVAL);
	for (unsigned i = 0; i < s->nPoints; i++) {
		CellEQPoint *p = &s->xy[i];
		if (strncmp((const char *)p->Tag, (const char *)tag, sizeof p->Tag) != 0) continue;
		float nx = offset ? p->x + x : x, ny = offset ? p->y + y : y;
		p->x = nx > 0.0f ? (nx < MAX_HZ ? nx : MAX_HZ) : 0.0f;
		p->y = ny > 0.0f ? ny : 0.0f;
		n++;
	}
	for (unsigned i = 1; i < s->nPoints; i++) place(s->xy, (int)i + 1, (int)i);
	return n;
}

int cellMSEQSetTag(CellEQSection *section, unsigned char *tag, float x, float y)
{
	ms_set_error(0);
	return tagged(section, tag, x, y, 0);
}

int cellMSEQOffsetTag(CellEQSection *section, unsigned char *tag, float offX, float offY)
{
	ms_set_error(0);
	return tagged(section, tag, offX, offY, 1);
}

/* Bands below the first and above the last point keep the value they have.  The
 * measured library writes nothing for a curve of only two points; this one does. */
int cellMSEQGet512Points(CellEQSection *section, float *values)
{
	ms_set_error(0);
	if (!section || !section->xy || !values) return fail(CELL_MS_ERROR_INVAL);
	const unsigned mode = section->curveSwitch;
	if (mode > CELL_MS_EQ_CUBIC) return fail(CELL_MS_ERROR_INVAL);
	for (unsigned k = 0; k + 1 < section->nPoints; k++) {
		const CellEQPoint *a = &section->xy[k], *b = a + 1;
		if (!(b->x > a->x)) continue;
		int from = cellMSEQGetFFTBand(a->x), to = cellMSEQGetFFTBand(b->x);
		if (from < 0 || to < 0) return fail(CELL_MS_ERROR_OUTOFRANGE);
		/* a line is measured in Hz, at the upper edge of each band; the two curves in whole bands */
		const int line = mode == CELL_MS_EQ_LINE, end = line ? (int)ceilf(b->x / BAND_HZ) : to;
		for (int i = from; i < end; i++) {
			float t = line ? ((float)(i + 1) * BAND_HZ - a->x) / (b->x - a->x) : (float)(i - from) / (float)(to - from);
			t = t > 0.0f ? (t < 1.0f ? t : 1.0f) : 0.0f;
			if (mode == CELL_MS_EQ_CURVE) t = 0.5f - 0.5f * cosf(3.14159265f * t);
			if (mode == CELL_MS_EQ_CUBIC) t = b->y >= a->y ? t * t * t : 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
			values[i] = (a->y + (b->y - a->y) * t) * GAIN_SCALE;
		}
	}
	return 0;
}

int cellMSEQInitMorphEQ(CellEQMorphSection *mSection, CellEQSection *start, CellEQSection *end)
{
	ms_set_error(0);
	if (!mSection) return fail(CELL_MS_ERROR_INVAL);
	return cellMSEQGet512Points(start, mSection->startVals) || cellMSEQGet512Points(end, mSection->endVals) ? -1 : 0;
}

int cellMSEQGet512PointsMorphed(CellEQMorphSection *mSection, float pos, float *values)
{
	ms_set_error(0);
	if (!mSection || !values) return fail(CELL_MS_ERROR_INVAL);
	if (!(pos >= 0.0f && pos <= 1.0f)) return fail(CELL_MS_ERROR_OUTOFRANGE);
	for (int i = 0; i < BANDS; i++)
		values[i] = mSection->startVals[i] + (mSection->endVals[i] - mSection->startVals[i]) * pos;
	return 0;
}
