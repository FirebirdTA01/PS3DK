/* Host test for libcontrol_console: cellConsoleScreenShot and the "screenshot"
 * command.  It supplies glReadPixels (the library's reference is weak) and
 * checks the .tga bytes against what it returned.  Built and run by
 * tests/sdk/libcontrol_console-test.sh; with -DSHOT_NO_GL it checks the
 * refusal when no GL library is linked. */
#include <cell/control_console.h>
#include <cell/console/plugins/screen_shot.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
#define ERR(code) (code)

#ifndef SHOT_NO_GL
/* the reads it was asked for, and a pattern: byte k of pixel i of row y = (y * 31 + i * 4 + k) & 0xff */
static int reads, last_x, rows_seen[64];
static unsigned last_format, last_type;
void glReadPixels(int x, int y, int width, int height, unsigned int format, unsigned int type, void *pixels)
{
	++reads;
	last_x = x;
	last_format = format;
	last_type = type;
	if (y >= 0 && y < 64)
		rows_seen[y]++;
	(void)height;
	for (int i = 0; i < width * 4; ++i)
		((uint8_t *)pixels)[i] = (uint8_t)(y * 31 + i);
}
#endif

#ifndef SHOT_NO_GL
static char out[8192];
static size_t out_len;
static void l_write(void *priv, const char *buf, int len)
{
	(void)priv;
	if (out_len + (size_t)len < sizeof out) {
		memcpy(out + out_len, buf, (size_t)len);
		out_len += (size_t)len;
		out[out_len] = '\0';
	}
}
static int l_read(void *priv, char **buf)
{
	(void)priv, (void)buf;
	return 0;
}
static unsigned int conn;
static const char *cmd(const char *line)
{
	out_len = 0;
	out[0] = '\0';
	cellConsoleProcessBatch(conn, line, (int)strlen(line));
	return out;
}

#endif

static long file_bytes(const char *path, uint8_t *buf, long cap)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	long n = (long)fread(buf, 1, (size_t)cap, f);
	fclose(f);
	return n;
}

int main(void)
{
	char dir[] = "/tmp/ccshotXXXXXX";
	if (!mkdtemp(dir)) {
		printf("cannot make a temporary directory\n");
		return 1;
	}
	char path[256];
	static uint8_t b[1 << 16];

#ifdef SHOT_NO_GL
	snprintf(path, sizeof path, "%s/nogl.tga", dir);
	CHECK(cellConsoleScreenShot(path, 0, 0, 4, 4) == ERR(CELL_CONSOLE_IO_ERROR), "no GL linked: IO_ERROR");
	CHECK(access(path, F_OK) != 0, "no GL linked: no file left behind");
	snprintf(path, sizeof path, "%s/nogl0.tga", dir);
	CHECK(cellConsoleScreenShot(path, 0, 0, 0, 4) == CELL_CONSOLE_OK && file_bytes(path, b, sizeof b) == 18,
	      "no GL linked: an empty region still writes the header");
#else
	/* -- argument checks, before and without cellConsoleInit -- */
	CHECK(cellConsoleScreenShot(NULL, 0, 0, 16, 16) == ERR(CELL_CONSOLE_EINVAL), "NULL file");
	CHECK(cellConsoleScreenShot("", 0, 0, 16, 16) == ERR(CELL_CONSOLE_EINVAL), "empty file name");
	snprintf(path, sizeof path, "%s/big.tga", dir);
	CHECK(cellConsoleScreenShot(path, 0, 0, 65536, 1) == ERR(CELL_CONSOLE_EINVAL) && access(path, F_OK) != 0,
	      "a width above 65535 refused, no file");
	CHECK(reads == 0, "refusals read nothing");
	snprintf(path, sizeof path, "%s/no/such/dir.tga", dir);
	CHECK(cellConsoleScreenShot(path, 0, 0, 4, 4) == ERR(CELL_CONSOLE_IO_ERROR), "unwritable path: IO_ERROR");

	/* -- a capture before init works (measured) -- */
	snprintf(path, sizeof path, "%s/a.tga", dir);
	memset(rows_seen, 0, sizeof rows_seen);
	CHECK(cellConsoleScreenShot(path, 0, 0, 16, 8) == CELL_CONSOLE_OK, "16x8 capture");
	long n = file_bytes(path, b, sizeof b);
	CHECK(n == 18 + 16 * 8 * 4, "size %ld", n);
	static const uint8_t hdr[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0, 8, 0, 32, 0};
	CHECK(memcmp(b, hdr, 18) == 0, "TGA header");
	CHECK(reads == 8 && last_format == 0x1908 && last_type == 0x1401, "one RGBA / unsigned byte read per row");
	int rows_ok = 1;
	for (int y = 0; y < 8; ++y)
		rows_ok &= rows_seen[y] == 1;
	CHECK(rows_ok, "rows 0..7 read once each");
	/* the stand-in returned RGBA bytes (y * 31 + i); the file holds BGRA: red and blue swapped */
	int px_ok = 1;
	for (int y = 0; y < 8; ++y)
		for (int i = 0; i < 64; ++i) {
			const int k = i % 4, src = k == 0 ? i + 2 : k == 2 ? i - 2 : i;
			px_ok &= b[18 + y * 64 + i] == (uint8_t)(y * 31 + src);
		}
	CHECK(px_ok, "pixels written as BGRA, bottom row first");

	snprintf(path, sizeof path, "%s/off.tga", dir);
	reads = 0;
	memset(rows_seen, 0, sizeof rows_seen);
	CHECK(cellConsoleScreenShot(path, 4, 2, 8, 4) == CELL_CONSOLE_OK, "offset capture");
	n = file_bytes(path, b, sizeof b);
	CHECK(n == 18 + 8 * 4 * 4 && b[8] == 0 && b[10] == 0 && b[12] == 8 && b[14] == 4, "offset header keeps origin 0");
	CHECK(reads == 4 && last_x == 4 && rows_seen[2] && rows_seen[5] && !rows_seen[1] && !rows_seen[6],
	      "offset: rows 2..5 at x 4");

	snprintf(path, sizeof path, "%s/zero.tga", dir);
	reads = 0;
	CHECK(cellConsoleScreenShot(path, 0, 0, 0, 0) == CELL_CONSOLE_OK && file_bytes(path, b, sizeof b) == 18 &&
	          b[12] == 0 && b[14] == 0 && reads == 0,
	      "0x0: header only, nothing read");

	/* -- the plugin -- */
	CHECK(cellConsoleScreenShotPluginInit() == ERR(CELL_CONSOLE_NOT_INITIALIZED), "plugin before init");
	CHECK(cellConsoleInit() == CELL_CONSOLE_OK, "init");
	conn = cellConsoleConnectionAdd(NULL, l_write, l_read, NULL);
	cmd("help\n");
	CHECK(!strstr(out, "screenshot"), "no command before the plugin");
	CHECK(cellConsoleScreenShotPluginInit() == CELL_CONSOLE_OK, "plugin init");
	CHECK(cellConsoleScreenShotPluginInit() == CELL_CONSOLE_OK, "plugin init again");
	cmd("help\n");
	CHECK(strncmp(out, "screenshot ", 11) == 0 && !strstr(out + 1, "\nscreenshot "), "listed once, first: [%s]", out);
	cmd("_dump_commands\n");
	CHECK(strstr(out, "screenshot\t") != NULL, "in _dump_commands");
	static const char *usage = "Usage: screenshot <file.tga> <width> <height>\n";
	CHECK(strcmp(cmd("screenshot\n"), usage) == 0, "no arguments: usage [%s]", out);
	snprintf(path, sizeof path, "%s/c1.tga", dir);
	char line[512];
	snprintf(line, sizeof line, "screenshot %s 16\n", path);
	CHECK(strcmp(cmd(line), usage) == 0 && access(path, F_OK) != 0, "one size: usage, no file");
	snprintf(line, sizeof line, "screenshot %s a b\n", path);
	CHECK(strcmp(cmd(line), usage) == 0, "non-numeric sizes: usage");
	snprintf(line, sizeof line, "screenshot %s -4 4\n", path);
	CHECK(strcmp(cmd(line), usage) == 0, "a negative size: usage");
	/* 4294967312 wraps to 16 in a 32-bit unsigned long (the PPU's): it must be refused
	 * as a size, not taken as 16 (review P2) */
	snprintf(line, sizeof line, "screenshot %s 4294967312 8\n", path);
	CHECK(strcmp(cmd(line), usage) == 0 && access(path, F_OK) != 0, "a size above 32 bits: usage, no file [%s]", out);
	snprintf(line, sizeof line, "screenshot %s 4294967295 8\n", path);
	CHECK(strstr(cmd(line), "not saved (") != NULL, "the largest 32-bit size parses and is then refused [%s]", out);
	CHECK(strstr(out, "-(4294967294,7) to file") != NULL, "its message shows the full size [%s]", out);
	snprintf(line, sizeof line, "screenshot %s 16 8\n", path);
	char want[512];
	snprintf(want, sizeof want, "Saving (0,0)-(15,7) to file %s\n", path);
	CHECK(strcmp(cmd(line), want) == 0, "saving message [%s]", out);
	CHECK(file_bytes(path, b, sizeof b) == 18 + 16 * 8 * 4, "the command wrote the file");
	snprintf(path, sizeof path, "%s/c2.tga", dir);
	snprintf(line, sizeof line, "screenshot %s 0 0 32 32\n", path);
	snprintf(want, sizeof want, "Saving (0,0)-(-1,-1) to file %s\n", path);
	CHECK(strcmp(cmd(line), want) == 0 && file_bytes(path, b, sizeof b) == 18, "0 0 (extra arguments ignored) [%s]", out);
	snprintf(path, sizeof path, "%s/no/such.tga", dir);
	snprintf(line, sizeof line, "screenshot %s 4 4\n", path);
	cmd(line);
	CHECK(strstr(out, "not saved (-4)") != NULL, "a failed save is reported [%s]", out);
	cellConsoleConnectionRemove(conn);
#endif

	printf("libcontrol_console shot host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
