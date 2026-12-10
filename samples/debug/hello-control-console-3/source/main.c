/* hello-control-console-3: performance tables.  A game loop publishes frame
 * timings and memory figures every frame; a scripted host lists the data
 * sets, picks one, reads its columns and groups, and fetches values.  Also
 * checks the framed _dump_commands and the hexadecimal _compatibility.
 * Prints CTLCON3_OK when every step checks out. */
#include <cell/control_console.h>
#include <cell/console/plugins/performance_data.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define EXPECT(cond, what)                                                                                             \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("CTLCON3 FAIL: %s\n", what);                                                                        \
		}                                                                                                              \
	} while (0)

/* ---- a TTY connection that keeps the last reply ---- */
static char reply[1024];
static size_t reply_len;

static void tty_write(void *priv, const char *buf, int len)
{
	(void)priv;
	printf("  console> %.*s", len, buf);
	if (reply_len + (size_t)len < sizeof reply) {
		memcpy(reply + reply_len, buf, (size_t)len);
		reply_len += (size_t)len;
		reply[reply_len] = '\0';
	}
}

static int tty_read_line(void *priv, char **buf)
{
	(void)priv, (void)buf;
	return 0;
}

static unsigned int conn;
static const char *host(const char *line)
{
	reply_len = 0;
	reply[0] = '\0';
	printf("  host> %s", line);
	cellConsoleProcessBatch(conn, line, (int)strlen(line));
	return reply;
}

int main(void)
{
	printf("CTLCON3 start\n");
	EXPECT(cellConsoleInit() == CELL_CONSOLE_OK, "Init");
	conn = cellConsoleConnectionAdd(NULL, tty_write, tty_read_line, NULL);

	/* frame timings (uint32, two groups) and memory (uint64) */
	unsigned int frame = cellConsolePerfDataSetColumns("frame", CELL_CONSOLE_PERF_TYPE_UINT32, 3, "cpu_us", "gpu_us",
	                                                   "draws");
	EXPECT(frame != 0 && frame < 0x80000000u, "frame data set");
	EXPECT(cellConsolePerfDataSetGroups(frame, 2, "time", "count") == CELL_CONSOLE_OK, "SetGroups");
	EXPECT(cellConsolePerfDataSetGroupMap(frame, 0, 0, 1) == CELL_CONSOLE_OK, "SetGroupMap");
	static const char *mem_cols[] = {"heap_bytes", "allocs"};
	unsigned int mem = cellConsolePerfDataSetColumnList("memory", CELL_CONSOLE_PERF_TYPE_UINT64, 2, mem_cols);
	EXPECT(mem != 0 && mem < 0x80000000u && mem != frame, "memory data set");

	/* the game loop: set this frame's numbers, then publish them */
	uint64_t heap = 64ull << 20;
	for (unsigned int f = 1; f <= 5; ++f) {
		cellConsolePerfDataSetValues(frame, 16000u + f, 9000u + f, 100u + f);
		cellConsolePerfDataIncrementDataCounter(frame);
		uint64_t mv[2] = {heap + f * 4096, 1000 + f};
		cellConsolePerfDataSetValueList(mem, mv);
		cellConsolePerfDataIncrementDataCounter(mem);
		cellConsolePoll();
	}
	/* a value set without publishing stays invisible until the next increment */
	cellConsolePerfDataSetValueByName(frame, "draws", 999u);

	EXPECT(strcmp(host("perf_data_set_list\n"), "PERF_DATA_SETS,2,frame,memory\n") == 0, "perf_data_set_list");
	EXPECT(strcmp(host("perf_list\n"), "PERF_LIST,uint32,3,cpu_us,gpu_us,draws\n") == 0, "perf_list (first set)");
	EXPECT(strcmp(host("perf_group_list\n"), "PERF_GROUP_LIST,2,time,count\nPERF_GROUP_MAP,3,0,0,1\n") == 0,
	       "perf_group_list");
	EXPECT(strcmp(host("perf_data cpu_us,gpu_us,draws\n"), "PERF_DATA,16005,9005,105\n") == 0,
	       "perf_data shows the last published frame");
	cellConsolePerfDataIncrementDataCounter(frame);
	EXPECT(strcmp(host("perf_data draws\n"), "PERF_DATA,999\n") == 0, "a new value after publishing");
	EXPECT(strcmp(host("perf_data_set memory\n"), "PERF_DATA_SET OK\n") == 0, "choose the memory set");
	EXPECT(strcmp(host("perf_data heap_bytes, allocs\n"), "PERF_DATA,67129344,1005\n") == 0, "uint64 values");
	EXPECT(strcmp(host("perf_data_set nosuch\n"), "PERF_DATA_SET BAD\n") == 0, "an unknown set");

	EXPECT(strncmp(host("_dump_commands\n"), "<COMMAND_DUMP_START>\nperf_data_set\t", 35) == 0,
	       "_dump_commands is framed and lists the perf commands first");
	EXPECT(strcmp(host("_compatibility 0x10000000\n"), "Compatibility set to 0x10000000\n") == 0 &&
	           cellConsoleGetCompatibility(conn) == 0x10000000u,
	       "_compatibility");
	EXPECT(strcmp(host("frobnicate\n"), "Unrecognized command\n") == 0, "unknown command");

	EXPECT(cellConsolePerfDataFree(frame) == CELL_CONSOLE_OK, "Free frame");
	EXPECT(cellConsolePerfDataFree(frame) == (unsigned int)CELL_CONSOLE_EINVAL, "Free twice");
	EXPECT(cellConsolePerfDataFree(mem) == CELL_CONSOLE_OK, "Free memory");
	EXPECT(strcmp(host("perf_data_set_list\n"), "PERF_DATA_SETS,0\n") == 0, "no sets left");
	EXPECT(cellConsoleConnectionRemove(conn) == CELL_CONSOLE_OK, "ConnectionRemove");

	if (failures == 0)
		printf("CTLCON3_OK\n");
	else
		printf("CTLCON3_FAILED %d\n", failures);
	return failures ? 1 : 0;
}
