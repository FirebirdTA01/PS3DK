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

SYS_PROCESS_PARAM(1001, 0x10000);

static volatile int g_done;

static void on_button(int button, void *userdata)
{
	(void)button;
	(void)userdata;
	g_done = 1;
}

static void on_sysutil_event(uint64_t status, uint64_t param, void *userdata)
{
	(void)param;
	(void)userdata;
	if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
		g_done = 1;
}

int main(void)
{
	int rc = cellSysutilRegisterCallback(0, on_sysutil_event, NULL);
	if (rc != 0) {
		printf("cellSysutilRegisterCallback failed: 0x%08x\n", (unsigned)rc);
		return 1;
	}

	rc = cellMsgDialogOpen2(CELL_MSGDIALOG_TYPE_SE_TYPE_NORMAL |
	                        CELL_MSGDIALOG_TYPE_BG_VISIBLE |
	                        CELL_MSGDIALOG_TYPE_BUTTON_TYPE_OK,
	                        "The animation of this sample is its icon on the XMB.\n"
	                        "Leave the program and select the icon to see it.",
	                        on_button, NULL, NULL);
	if (rc != 0) {
		printf("cellMsgDialogOpen2 failed: 0x%08x\n", (unsigned)rc);
		cellSysutilUnregisterCallback(0);
		return 1;
	}

	while (!g_done) {
		cellSysutilCheckCallback();
		usleep(16 * 1000);
	}

	cellMsgDialogAbort();
	cellSysutilUnregisterCallback(0);
	printf("hello-ppu-xmb-icon: done\n");
	return 0;
}
