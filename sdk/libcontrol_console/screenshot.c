/* libcontrol_console: cellConsoleScreenShot and the "screenshot" command.
 *
 * Measured behaviour: the region is read one row at a time from the bottom row
 * up and written as BGRA after an 18-byte uncompressed true-colour TGA header
 * (origin fields 0, 16-bit width and height, 32 bits per pixel).  The rows are
 * read as RGBA and swapped, because PSGL's glReadPixels supports only RGBA.  GL is
 * a weak reference, so the library does not pull in PSGL: an application
 * without it gets CELL_CONSOLE_IO_ERROR. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/control_console.h>
#include <cell/console/plugins/screen_shot.h>

#include "console_internal.h"

extern void glReadPixels(int x, int y, int width, int height, unsigned int format, unsigned int type, void *pixels)
	__attribute__((weak));

#define CCS_GL_RGBA          0x1908u
#define CCS_GL_UNSIGNED_BYTE 0x1401u
#define CCS_MAX_SIDE         0xFFFFu   /* the TGA header holds 16-bit sizes */

int cellConsoleScreenShot(const char *pcFile, unsigned int uiX, unsigned int uiY, unsigned int uiWidth,
                          unsigned int uiHeight)
{
	if (!pcFile || !*pcFile || uiWidth > CCS_MAX_SIDE || uiHeight > CCS_MAX_SIDE)
		return CELL_CONSOLE_EINVAL;
	const int pixels = uiWidth != 0 && uiHeight != 0;
	if (pixels && !glReadPixels)
		return CELL_CONSOLE_IO_ERROR;   /* no GL library linked */
	unsigned char *row = NULL;
	if (pixels && !(row = malloc((size_t)uiWidth * 4u)))
		return CELL_CONSOLE_ENOMEM;
	FILE *f = fopen(pcFile, "wb");
	if (!f) {
		free(row);
		return CELL_CONSOLE_IO_ERROR;
	}
	const unsigned char header[18] = {
		0, 0, 2,                     /* no id, no colour map, uncompressed true colour */
		0, 0, 0, 0, 0,               /* colour map spec */
		0, 0, 0, 0,                  /* x and y origin */
		(unsigned char)uiWidth, (unsigned char)(uiWidth >> 8),
		(unsigned char)uiHeight, (unsigned char)(uiHeight >> 8),
		32, 0,                       /* bits per pixel, descriptor (bottom-left origin) */
	};
	int ok = fwrite(header, 1, sizeof header, f) == sizeof header;
	for (unsigned int r = 0; ok && pixels && r < uiHeight; ++r) {
		/* RGBA is the readback every GL here supports (PSGL refuses BGRA); the TGA
		 * wants BGRA, so swap red and blue.  A refused read leaves the row black. */
		memset(row, 0, (size_t)uiWidth * 4u);
		glReadPixels((int)uiX, (int)(uiY + r), (int)uiWidth, 1, CCS_GL_RGBA, CCS_GL_UNSIGNED_BYTE, row);
		for (unsigned int i = 0; i < uiWidth; ++i) {
			const unsigned char red = row[i * 4u];
			row[i * 4u] = row[i * 4u + 2u];
			row[i * 4u + 2u] = red;
		}
		ok = fwrite(row, 4, uiWidth, f) == uiWidth;
	}
	ok = (fclose(f) == 0) && ok;
	free(row);
	return ok ? CELL_CONSOLE_OK : CELL_CONSOLE_IO_ERROR;
}

/* "123" -> 123; anything but decimal digits, or a value above 0xFFFFFFFF, fails.
 * The bound is checked before each step: unsigned long is 32 bits on the PPU, and
 * a wrapped value (4294967312 -> 16) would pass the size limit. */
static int ccs_uint(const char *s, unsigned long *out)
{
	if (!*s || strlen(s) > 10)
		return 0;
	unsigned long v = 0;
	for (; *s; ++s) {
		if (*s < '0' || *s > '9')
			return 0;
		const unsigned long d = (unsigned long)(*s - '0');
		if (v > (0xFFFFFFFFul - d) / 10u)
			return 0;
		v = v * 10u + d;
	}
	*out = v;
	return 1;
}

/* The next space- or tab-separated word at *p (terminated in place), or NULL. */
static char *ccs_word(char **p)
{
	char *s = *p;
	while (*s == ' ' || *s == '\t')
		++s;
	if (!*s)
		return NULL;
	char *w = s;
	while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n')
		++s;
	if (*s)
		*s++ = '\0';
	*p = s;
	return w;
}

static CellConsoleInputProcessorResult ccs_cmd(unsigned int conn, const char *line, void *priv, int cont)
{
	(void)priv, (void)cont;
	cc_ref r = cc_ref_now(conn);
	char *buf = malloc(strlen(line) + 1);
	if (!buf) {
		cc_puts(r, "screenshot: out of memory\n");
		return CELL_CONSOLE_INPUT_PROCESSED;
	}
	strcpy(buf, line);
	char *at = buf;
	(void)ccs_word(&at);   /* the keyword */
	const char *file = ccs_word(&at);
	const char *ws = ccs_word(&at);
	const char *hs = ccs_word(&at);
	unsigned long w = 0, h = 0;
	/* measured: three arguments with a numeric width and height, extra arguments ignored */
	if (!file || !ws || !hs || !ccs_uint(ws, &w) || !ccs_uint(hs, &h)) {
		cc_puts(r, "Usage: screenshot <file.tga> <width> <height>\n");
		free(buf);
		return CELL_CONSOLE_INPUT_PROCESSED;
	}
	/* long long: w and h reach 0xFFFFFFFF, past a 32-bit long (the PPU's) */
	cc_printf(r, "Saving (0,0)-(%lld,%lld) to file %s\n", (long long)w - 1, (long long)h - 1, file);
	const int rc = w > CCS_MAX_SIDE || h > CCS_MAX_SIDE ? CELL_CONSOLE_EINVAL
	                                                     : cellConsoleScreenShot(file, 0, 0, (unsigned)w, (unsigned)h);
	if (rc != CELL_CONSOLE_OK)
		cc_printf(r, "screenshot: not saved (%d)\n", rc);
	free(buf);
	return CELL_CONSOLE_INPUT_PROCESSED;
}

int cellConsoleScreenShotPluginInit(void)
{
	static int added;
	if (!cellConsoleInitialized())
		return CELL_CONSOLE_NOT_INITIALIZED;
	if (added)
		return CELL_CONSOLE_OK;
	const int rc = (int)cellConsoleInputProcessorAdd("screenshot", "Save the screen to a TGA file",
	                                                 "<string file> <uint width> <uint height>", NULL, ccs_cmd);
	if (rc == CELL_CONSOLE_OK)
		added = 1;
	return rc;
}
