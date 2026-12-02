/*
 * hello-ppu-mouse-datalist - buffered mouse input.
 *
 * cellMouseGetData returns only the newest sample; cellMouseGetDataList
 * returns every sample queued since the previous call (up to
 * CELL_MOUSE_MAX_DATA_LIST), so fast motion between frames is not lost.
 * The sample polls port 0 for five seconds, sums the motion it sees,
 * reads one raw report and the tablet-mode information, and exits.
 * With no mouse connected each query returns an error code, which is
 * printed; the sample still ends with MOUSELIST EXIT clean.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <sys/process.h>
#include <cell/mouse.h>

SYS_PROCESS_PARAM(1001, 0x10000);

#define POLL_FRAMES 100            /* 100 x 50 ms = 5 s */

int main(void)
{
	printf("MOUSELIST start (move or click a USB mouse on port 0)\n");

	int32_t rc = cellMouseInit(1);
	if (rc != CELL_OK) {
		printf("MOUSELIST cellMouseInit -> 0x%08x\n", (unsigned)rc);
		printf("MOUSELIST EXIT error\n");
		return 1;
	}

	CellMouseInfo info;
	memset(&info, 0, sizeof(info));
	rc = cellMouseGetInfo(&info);
	printf("MOUSELIST info rc=0x%08x max=%u connected=%u status0=%u\n",
	       (unsigned)rc, (unsigned)info.max_connect, (unsigned)info.now_connect,
	       (unsigned)info.status[0]);

	CellMouseInfoTablet tablet;
	memset(&tablet, 0, sizeof(tablet));
	rc = cellMouseInfoTabletMode(0, &tablet);
	printf("MOUSELIST tablet rc=0x%08x supported=%u mode=%u\n",
	       (unsigned)rc, (unsigned)tablet.is_supported, (unsigned)tablet.mode);

	cellMouseClearBuf(0);

	uint32_t lists = 0, samples = 0, max_in_one = 0, buttons_seen = 0;
	int32_t sum_x = 0, sum_y = 0, sum_wheel = 0;
	int32_t last_rc = CELL_OK;
	for (int frame = 0; frame < POLL_FRAMES; ++frame) {
		CellMouseDataList list;
		memset(&list, 0, sizeof(list));
		rc = cellMouseGetDataList(0, &list);
		last_rc = rc;
		if (rc == CELL_OK && list.list_num > 0) {
			uint32_t n = list.list_num;
			if (n > CELL_MOUSE_MAX_DATA_LIST)
				n = CELL_MOUSE_MAX_DATA_LIST;
			++lists;
			samples += n;
			if (n > max_in_one)
				max_in_one = n;
			for (uint32_t i = 0; i < n; ++i) {
				sum_x += list.list[i].x_axis;
				sum_y += list.list[i].y_axis;
				sum_wheel += list.list[i].wheel;
				buttons_seen |= list.list[i].buttons;
			}
		}
		usleep(50 * 1000);
	}
	printf("MOUSELIST lists=%u samples=%u max_per_list=%u dx=%d dy=%d wheel=%d buttons=0x%02x last_rc=0x%08x\n",
	       (unsigned)lists, (unsigned)samples, (unsigned)max_in_one, (int)sum_x, (int)sum_y,
	       (int)sum_wheel, (unsigned)buttons_seen, (unsigned)last_rc);

	CellMouseRawData raw;
	memset(&raw, 0, sizeof(raw));
	rc = cellMouseGetRawData(0, &raw);
	printf("MOUSELIST raw rc=0x%08x len=%d\n", (unsigned)rc, (int)raw.len);

	rc = cellMouseEnd();
	printf("MOUSELIST end rc=0x%08x\n", (unsigned)rc);
	printf("MOUSELIST EXIT %s\n", rc == CELL_OK ? "clean" : "error");
	return rc == CELL_OK ? 0 : 1;
}
