/*
 * hello-ppu-xmb-icon: a program with an animated icon on the XMB.
 *
 * The animation is no part of the program.  It is the file ICON1.PAM beside
 * PARAM.SFO in the package (see CMakeLists.txt), and the XMB plays it while the
 * icon of the installed program is selected.  The program itself shows one
 * message.
 */

#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include <sys/process.h>

#include <cell/sysutil.h>
#include <cell/msg_dialog.h>

#include "display.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static volatile int g_done;
static volatile int g_dialog_open;

static void on_button(int button, void *userdata)
{
	(void)button;
	(void)userdata;
	g_dialog_open = 0;
	g_done = 1;
}

static void on_sysutil_event(uint64_t status, uint64_t param, void *userdata)
{
	(void)param;
	(void)userdata;
	if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
		g_done = 1;
}

static int open_dialog(void)
{
	return cellMsgDialogOpen2(CELL_MSGDIALOG_TYPE_SE_TYPE_NORMAL |
	                          CELL_MSGDIALOG_TYPE_BG_VISIBLE |
	                          CELL_MSGDIALOG_TYPE_BUTTON_TYPE_OK,
	                          "The animation of this sample is its icon on the XMB.\n"
	                          "Leave the program and select the icon to see it.",
	                          on_button, NULL, NULL);
}

/* The system draws the message over our picture. Keep presenting frames
 * even when the background stays the same. */
static int show_message(void)
{
	int buffers_left = 2;
	while (!g_done) {
		int rc = cellSysutilCheckCallback();
		if (rc != 0 || g_done)
			return rc;

		int ready = ds3_display_ready();
		if (ready < 0)
			return ready;
		if (!ready) {
			usleep(2000);
			continue;
		}

		ds3_display_begin();
		ds3_display_text(0.06f, 0.08f, 1.2f, 0xffffffff, "Animated XMB icon");
		rc = ds3_display_end();
		if (rc != 0)
			return rc;

		/* Give both display buffers a picture before opening the dialog. */
		if (buffers_left && --buffers_left == 0) {
			rc = open_dialog();
			if (rc != 0)
				return rc;
			g_dialog_open = 1;
		}
	}
	return 0;
}

int main(void)
{
	int rc = cellSysutilRegisterCallback(0, on_sysutil_event, NULL);
	if (rc != 0) {
		printf("cellSysutilRegisterCallback failed: 0x%08x\n", (unsigned)rc);
		return 1;
	}

	rc = ds3_display_open();
	if (rc == 0)
		rc = show_message();
	if (g_dialog_open)
		cellMsgDialogAbort();
	cellSysutilUnregisterCallback(0);
	ds3_display_close();
	if (rc != 0) {
		printf("hello-ppu-xmb-icon: display or dialog failed: 0x%08x\n", (unsigned)rc);
		return 1;
	}
	printf("hello-ppu-xmb-icon: done\n");
	return 0;
}
