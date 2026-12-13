/* hello-control-console-5: the screenshot plugin.  Clears the PSGL screen to a
 * known colour, saves a region with cellConsoleScreenShot before the swap, and
 * saves another through the "screenshot" console command; then reads both .tga
 * files back and checks the header and the pixels (BGRA, so blue comes first).
 * Prints CTLCON5_OK, or CTLCON5_FAIL with the problems. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <GLES/gl.h>
#include <PSGL/psgl.h>
#include <cell/control_console.h>
#include <cell/console/plugins/screen_shot.h>
#include <sys/process.h>

SYS_PROCESS_PARAM(1001, 0x100000);

static int failures;
#define EXPECT(cond, ...)                                                                                              \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("hello-control-console-5: FAIL ");                                                                  \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
		}                                                                                                              \
	} while (0)

static char out[1024];
static size_t out_len;
static void on_write(void *priv, const char *buf, int len)
{
	(void)priv;
	if (out_len + (size_t)len < sizeof out) {
		memcpy(out + out_len, buf, (size_t)len);
		out_len += (size_t)len;
		out[out_len] = '\0';
	}
}
static int on_read(void *priv, char **buf)
{
	(void)priv, (void)buf;
	return 0;
}

static uint8_t file[18 + 64 * 64 * 4];

/* Read a .tga back: its size, and whether every pixel is the cleared colour (BGRA, +-2). */
static long check_tga(const char *path, unsigned w, unsigned h, int *pixels_ok)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	long n = (long)fread(file, 1, sizeof file, f);
	fclose(f);
	*pixels_ok = n == (long)(18 + w * h * 4) && file[2] == 2 && file[12] == (uint8_t)w && file[14] == (uint8_t)h &&
	             file[16] == 32;
	for (unsigned i = 0; *pixels_ok && i < w * h; ++i) {
		const uint8_t *p = file + 18 + i * 4;
		const int b = p[0], g = p[1], r = p[2];
		*pixels_ok = b >= 189 && b <= 193 && g >= 126 && g <= 130 && r >= 62 && r <= 66;
		if (!*pixels_ok)
			printf("hello-control-console-5: pixel %u is b%d g%d r%d\n", i, b, g, r);
	}
	return n;
}

int main(void)
{
	PSGLinitOptions options = {0};
	psglInit(&options);
	PSGLdevice *device = psglCreateDeviceAuto(0, 0, 0);
	PSGLcontext *context = psglGetCurrentContext();
	if (!context)
		context = psglCreateContext();
	if (!device || !context) {
		printf("hello-control-console-5: PSGL init failed\nCTLCON5_FAIL 1\n");
		return 1;
	}
	psglMakeCurrent(context, device);
	GLuint width = 0, height = 0;
	psglGetRenderBufferDimensions(device, &width, &height);
	glViewport(0, 0, (GLsizei)width, (GLsizei)height);
	/* 64/255, 128/255, 191/255 */
	glClearColor(0.25f, 0.5f, 0.75f, 1.0f);

	EXPECT(cellConsoleScreenShot(NULL, 0, 0, 4, 4) == CELL_CONSOLE_EINVAL, "NULL file name is refused");
	EXPECT(cellConsoleScreenShotPluginInit() == CELL_CONSOLE_NOT_INITIALIZED, "plugin before cellConsoleInit");
	EXPECT(cellConsoleInit() == CELL_CONSOLE_OK, "cellConsoleInit");
	EXPECT(cellConsoleScreenShotPluginInit() == CELL_CONSOLE_OK, "plugin init");
	unsigned int conn = cellConsoleConnectionAdd(NULL, on_write, on_read, NULL);

	int ok = 0;
	for (int frame = 0; frame < 3; ++frame) {
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glFinish();
		if (frame == 2) {
			/* after drawing, before the swap */
			EXPECT(cellConsoleScreenShot("/dev_hdd0/tmp/ctlcon5-api.tga", 8, 8, 32, 16) == CELL_CONSOLE_OK,
			       "cellConsoleScreenShot");
			out_len = 0;
			static const char line[] = "screenshot /dev_hdd0/tmp/ctlcon5-cmd.tga 16 8\n";
			cellConsoleProcessBatch(conn, line, (int)(sizeof line - 1));
			EXPECT(strcmp(out, "Saving (0,0)-(15,7) to file /dev_hdd0/tmp/ctlcon5-cmd.tga\n") == 0,
			       "screenshot command reply [%s]", out);
		}
		psglSwap();
	}

	long n = check_tga("/dev_hdd0/tmp/ctlcon5-api.tga", 32, 16, &ok);
	EXPECT(n == 18 + 32 * 16 * 4, "api file size %ld", n);
	EXPECT(ok, "api file header and pixels are the cleared colour");
	n = check_tga("/dev_hdd0/tmp/ctlcon5-cmd.tga", 16, 8, &ok);
	EXPECT(n == 18 + 16 * 8 * 4, "command file size %ld", n);
	EXPECT(ok, "command file header and pixels are the cleared colour");

	cellConsoleConnectionRemove(conn);
	psglDestroyContext(context);
	psglDestroyDevice(device);
	psglExit();
	if (failures)
		printf("CTLCON5_FAIL %d\n", failures);
	else
		printf("CTLCON5_OK\n");
	return failures ? 1 : 0;
}
