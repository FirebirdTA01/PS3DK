/* Host test for libcontrol_console batch 3: performance data sets and the
 * perf_* commands, through a loopback connection.  Built and run by
 * tests/sdk/libcontrol_console-test.sh. */
#include <cell/control_console.h>
#include <cell/console/plugins/performance_data.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
#define ERR(code) ((unsigned int)(code))

static int allocs, frees;
static void *t_memalign(size_t align, size_t size)
{
	(void)align;
	++allocs;
	return malloc(size ? size : 1);
}
static void t_free(void *p)
{
	++frees;
	free(p);
}

static char out[16384];
static size_t out_len;
static unsigned int free_on_write; /* a data set to free from inside a write callback */
static int replace_on_write;       /* replace the connection from inside a write callback */
static char out2[1024];
static size_t out2_len;
static void l_write2(void *priv, const char *buf, int len)
{
	(void)priv;
	if (out2_len + (size_t)len < sizeof out2) {
		memcpy(out2 + out2_len, buf, (size_t)len);
		out2_len += (size_t)len;
		out2[out2_len] = '\0';
	}
}
static int l_read(void *priv, char **buf);
static unsigned int conn;
static void l_write(void *priv, const char *buf, int len)
{
	(void)priv;
	if (replace_on_write) {
		replace_on_write = 0;
		cellConsoleConnectionRemove(conn);
		conn = cellConsoleConnectionAdd(NULL, l_write2, l_read, NULL); /* takes the same slot */
		out2_len = 0;
		out2[0] = '\0';
	}
	if (free_on_write) {
		cellConsolePerfDataFree(free_on_write);
		free_on_write = 0;
	}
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
static const char *cmd(const char *line)
{
	out_len = 0;
	out[0] = '\0';
	cellConsoleProcessBatch(conn, line, (int)strlen(line));
	return out;
}
#define EXPECT_OUT(line, want) CHECK(strcmp(cmd(line), want) == 0, "%s -> [%s], want [%s]", line, out, want)

int main(void)
{
	/* -- before init -- */
	CHECK(cellConsolePerfDataSetColumns("early", CELL_CONSOLE_PERF_TYPE_UINT32, 1, "a") ==
	          ERR(CELL_CONSOLE_NOT_INITIALIZED),
	      "SetColumns before init");
	CHECK(cellConsolePerfDataIncrementDataCounter(1) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "Increment before init");
	CHECK(CELL_CONSOLE_PERF_TYPE_DOUBLE == 0 && CELL_CONSOLE_PERF_TYPE_UINT32 == 1 && CELL_CONSOLE_PERF_TYPE_UINT64 == 2,
	      "type values");

	CHECK(cellConsoleInitWithAllocator(t_memalign, t_free) == CELL_CONSOLE_OK, "init");
	conn = cellConsoleConnectionAdd(NULL, l_write, l_read, NULL);

	/* -- the perf commands appear with the first data set -- */
	cmd("help\n");
	CHECK(!strstr(out, "perf_data"), "no perf commands before a data set");
	CHECK(cellConsolePerfDataSetColumns("x", CELL_CONSOLE_PERF_TYPE_UINT32, 0) == ERR(CELL_CONSOLE_EINVAL), "no columns");
	CHECK(cellConsolePerfDataSetColumns(NULL, CELL_CONSOLE_PERF_TYPE_UINT32, 1, "a") == ERR(CELL_CONSOLE_EINVAL),
	      "no name (refused, not dereferenced)");
	CHECK(cellConsolePerfDataSetColumns("x", (CellConsolePerfDataType)7, 1, "a") == ERR(CELL_CONSOLE_EINVAL), "bad type");
	CHECK(cellConsolePerfDataSetColumns("x", CELL_CONSOLE_PERF_TYPE_UINT32, 2, "a", NULL) == ERR(CELL_CONSOLE_EINVAL),
	      "a NULL column name");
	CHECK(cellConsolePerfDataSetColumns("x", CELL_CONSOLE_PERF_TYPE_UINT32, 1, "a,b") == ERR(CELL_CONSOLE_EINVAL),
	      "a column name with a comma");
	unsigned int t = cellConsolePerfDataSetColumns("frame", CELL_CONSOLE_PERF_TYPE_UINT32, 3, "cpu_us", "gpu_us", "draws");
	CHECK(t != 0 && t < 0x80000000u, "SetColumns returns a handle (0x%x)", t);
	cmd("help\n");
	CHECK(strncmp(out, "perf_data_set    ", 17) == 0 && strstr(out, "\nperf_data_set_list ") && strstr(out, "\nperf_data        ") &&
	          strstr(out, "\nperf_group_list  ") && strstr(out, "\nperf_list        ") &&
	          strstr(out, "perf_list") < strstr(out, "_dump_variables"),
	      "the five perf commands come first in help: [%s]", out);
	cmd("_dump_commands\n");
	CHECK(strstr(out, "\nperf_data\t") && strstr(out, "\t<string name>, ...\n"), "perf_data usage for tools");

	/* -- groups and the group map -- */
	CHECK(cellConsolePerfDataSetGroupMap(t, 0, 0, 1) == ERR(CELL_CONSOLE_EINVAL), "a map before the groups exist");
	CHECK(cellConsolePerfDataSetGroups(t, 2, "time", "count") == CELL_CONSOLE_OK, "SetGroups");
	CHECK(cellConsolePerfDataSetGroupMap(t, 0, 0, 2) == ERR(CELL_CONSOLE_EINVAL), "group index out of range");
	CHECK(cellConsolePerfDataSetGroupMap(t, 0, 0, 1) == CELL_CONSOLE_OK, "SetGroupMap");
	EXPECT_OUT("perf_group_list\n", "PERF_GROUP_LIST,2,time,count\nPERF_GROUP_MAP,3,0,0,1\n");
	EXPECT_OUT("perf_list\n", "PERF_LIST,uint32,3,cpu_us,gpu_us,draws\n");

	/* -- values: published by IncrementDataCounter -- */
	CHECK(cellConsolePerfDataSetValues(t, 1200u, 3400u, 57u) == CELL_CONSOLE_OK, "SetValues");
	EXPECT_OUT("perf_data cpu_us\n", "PERF_DATA,0\n"); /* nothing published yet */
	CHECK(cellConsolePerfDataIncrementDataCounter(t) == CELL_CONSOLE_OK, "IncrementDataCounter");
	EXPECT_OUT("perf_data cpu_us,gpu_us,draws\n", "PERF_DATA,1200,3400,57\n");
	EXPECT_OUT("perf_data cpu_us, gpu_us ,draws\n", "PERF_DATA,1200,3400,57\n");
	EXPECT_OUT("perf_data draws\n", "PERF_DATA,57\n");
	EXPECT_OUT("perf_data\n", "PERF_DATA\n");
	EXPECT_OUT("perf_data nosuch\n", "PERF_DATA,\n");
	EXPECT_OUT("perf_data cpu_us,nosuch\n", "PERF_DATA,\n");
	EXPECT_OUT("perf_data cpu_us gpu_us\n", "PERF_DATA,\n"); /* names are comma-separated */
	CHECK(cellConsolePerfDataSetValueByIndex(t, 2, 99u) == CELL_CONSOLE_OK, "SetValueByIndex");
	CHECK(cellConsolePerfDataSetValueByName(t, "cpu_us", 1500u) == CELL_CONSOLE_OK, "SetValueByName");
	CHECK(cellConsolePerfDataSetValueByName(t, "nosuch", 1u) == ERR(CELL_CONSOLE_EINVAL), "unknown column name");
	CHECK(cellConsolePerfDataSetValueByIndex(t, 7, 1u) == ERR(CELL_CONSOLE_EINVAL), "column index out of range");
	EXPECT_OUT("perf_data cpu_us,draws\n", "PERF_DATA,1200,57\n"); /* not published yet */
	cellConsolePerfDataIncrementDataCounter(t);
	EXPECT_OUT("perf_data cpu_us,gpu_us,draws\n", "PERF_DATA,1500,3400,99\n");
	cellConsolePerfDataIncrementDataCounter(t);
	EXPECT_OUT("perf_data cpu_us\n", "PERF_DATA,1500\n"); /* a repeated increment publishes the same values */

	/* -- double and uint64 sets, list forms, choosing the current set -- */
	unsigned int td = cellConsolePerfDataSetColumns("dbl", CELL_CONSOLE_PERF_TYPE_DOUBLE, 2, "x", "y");
	static const char *names64[] = {"bytes", "allocs"};
	unsigned int tq = cellConsolePerfDataSetColumnList("mem", CELL_CONSOLE_PERF_TYPE_UINT64, 2, names64);
	CHECK(td != t && tq != td && td < 0x80000000u && tq < 0x80000000u, "distinct handles");
	CHECK(cellConsolePerfDataSetColumnList("bad", CELL_CONSOLE_PERF_TYPE_UINT64, 2, NULL) == ERR(CELL_CONSOLE_EINVAL),
	      "ColumnList with no names");
	EXPECT_OUT("perf_data_set_list\n", "PERF_DATA_SETS,3,frame,dbl,mem\n");
	EXPECT_OUT("perf_list\n", "PERF_LIST,uint32,3,cpu_us,gpu_us,draws\n"); /* the first set is current */
	EXPECT_OUT("perf_data_set dbl\n", "PERF_DATA_SET OK\n");
	EXPECT_OUT("perf_list\n", "PERF_LIST,double,2,x,y\n");
	EXPECT_OUT("perf_group_list\n", "PERF_GROUP_LIST,0\nPERF_GROUP_MAP,2,0,0\n");
	cellConsolePerfDataSetValues(td, 1.5, 2.25);
	cellConsolePerfDataIncrementDataCounter(td);
	EXPECT_OUT("perf_data x,y\n", "PERF_DATA,1.500000,2.250000\n");
	double dv[2] = {-0.5, 1e6};
	CHECK(cellConsolePerfDataSetValueList(td, dv) == CELL_CONSOLE_OK, "SetValueList (double)");
	cellConsolePerfDataIncrementDataCounter(td);
	EXPECT_OUT("perf_data y,x\n", "PERF_DATA,1000000.000000,-0.500000\n");
	{
		/* large doubles print in full */
		char want[512];
		double big[2] = {1e100, 1.7976931348623157e308};
		cellConsolePerfDataSetValueList(td, big);
		cellConsolePerfDataIncrementDataCounter(td);
		snprintf(want, sizeof want, "PERF_DATA,%f,%f\n", big[0], big[1]);
		CHECK(strcmp(cmd("perf_data x,y\n"), want) == 0 && strlen(want) > 400, "1e100 and DBL_MAX in full (%zu bytes)",
		      strlen(out));
	}
	{
		/* a query of more than 64 valid names */
		static const char *many[70];
		static char names[70][16];
		for (int i = 0; i < 70; ++i) {
			snprintf(names[i], sizeof names[i], "c%d", i);
			many[i] = names[i];
		}
		unsigned int tw = cellConsolePerfDataSetColumnList("wide", CELL_CONSOLE_PERF_TYPE_UINT32, 70, many);
		uint32_t wv[70];
		for (int i = 0; i < 70; ++i)
			wv[i] = (uint32_t)i;
		cellConsolePerfDataSetValueList(tw, wv);
		cellConsolePerfDataIncrementDataCounter(tw);
		EXPECT_OUT("perf_data_set wide\n", "PERF_DATA_SET OK\n");
		char q[1024] = "perf_data ", want[1024] = "PERF_DATA";
		for (int i = 0; i < 70; ++i) {
			char part[16];
			snprintf(part, sizeof part, i ? ",c%d" : "c%d", i);
			strcat(q, part);
			snprintf(part, sizeof part, ",%d", i);
			strcat(want, part);
		}
		strcat(q, "\n");
		strcat(want, "\n");
		CHECK(strcmp(cmd(q), want) == 0, "a 70-name query is answered in full");
		CHECK(cellConsolePerfDataFree(tw) == CELL_CONSOLE_OK, "free the wide set");
		EXPECT_OUT("perf_data_set dbl\n", "PERF_DATA_SET OK\n");
	}
	EXPECT_OUT("perf_data_set mem\n", "PERF_DATA_SET OK\n");
	static const char *gnames[] = {"heap"};
	static unsigned int gmap[] = {0, 0};
	CHECK(cellConsolePerfDataSetGroupList(tq, 1, gnames) == CELL_CONSOLE_OK, "SetGroupList");
	CHECK(cellConsolePerfDataSetGroupMapList(tq, gmap) == CELL_CONSOLE_OK, "SetGroupMapList");
	EXPECT_OUT("perf_group_list\n", "PERF_GROUP_LIST,1,heap\nPERF_GROUP_MAP,2,0,0\n");
	uint64_t qv[2] = {12345678901ull, 42};
	CHECK(cellConsolePerfDataSetValueList(tq, qv) == CELL_CONSOLE_OK, "SetValueList (uint64)");
	CHECK(cellConsolePerfDataSetValueByIndex(tq, 0, (uint64_t)5000000000ull) == CELL_CONSOLE_OK, "ByIndex (uint64)");
	cellConsolePerfDataIncrementDataCounter(tq);
	EXPECT_OUT("perf_data bytes,allocs\n", "PERF_DATA,5000000000,42\n");
	cellConsolePerfDataSetValues(tq, (uint64_t)18446744073709551615ull, (uint64_t)7);
	cellConsolePerfDataIncrementDataCounter(tq);
	EXPECT_OUT("perf_data bytes\n", "PERF_DATA,18446744073709551615\n");
	uint32_t uv[3] = {1, 2, 3};
	CHECK(cellConsolePerfDataSetValueList(t, uv) == CELL_CONSOLE_OK, "SetValueList (uint32)");
	cellConsolePerfDataIncrementDataCounter(t);
	EXPECT_OUT("perf_data_set frame\n", "PERF_DATA_SET OK\n");
	EXPECT_OUT("perf_data draws,cpu_us\n", "PERF_DATA,3,1\n");
	EXPECT_OUT("perf_data_set nosuch\n", "PERF_DATA_SET BAD\n");
	EXPECT_OUT("perf_data_set\n", "PERF_DATA_SET BAD\n");
	EXPECT_OUT("perf_list\n", "PERF_LIST,uint32,3,cpu_us,gpu_us,draws\n"); /* a BAD choice keeps the current set */
	unsigned int t2 = cellConsolePerfDataSetColumns("frame", CELL_CONSOLE_PERF_TYPE_UINT32, 1, "dup");
	CHECK(t2 < 0x80000000u && t2 != t, "a repeated name makes a second set");
	EXPECT_OUT("perf_data_set_list\n", "PERF_DATA_SETS,4,frame,dbl,mem,frame\n");

	/* -- a reply is not carried over to a connection that replaces the asker -- */
	{
		unsigned int old = conn;
		replace_on_write = 1;
		cmd("perf_list\n");
		CHECK(conn == old, "the newcomer took the same slot");
		CHECK(strstr(out2, "PERF_LIST") == NULL && strstr(out2, "cpu_us") == NULL,
		      "the newcomer got none of the old reply: [%s]", out2);
		cellConsoleConnectionRemove(conn);
		conn = cellConsoleConnectionAdd(NULL, l_write, l_read, NULL);
	}

	/* -- free -- */
	CHECK(cellConsolePerfDataFree(t2) == CELL_CONSOLE_OK, "Free");
	CHECK(cellConsolePerfDataFree(t2) == ERR(CELL_CONSOLE_EINVAL), "Free twice");
	CHECK(cellConsolePerfDataFree(0xdead) == ERR(CELL_CONSOLE_EINVAL), "Free of an unknown handle");
	CHECK(cellConsolePerfDataIncrementDataCounter(t2) == ERR(CELL_CONSOLE_EINVAL), "a freed set is gone");
	CHECK(cellConsolePerfDataSetValues(t2, 1u) == ERR(CELL_CONSOLE_EINVAL), "values of a freed set");
	CHECK(cellConsolePerfDataFree(t) == CELL_CONSOLE_OK, "free the current set");
	EXPECT_OUT("perf_list\n", "PERF_LIST,double,2,x,y\n"); /* the next live set becomes current */

	/* -- a set freed from a callback while a command is using it -- */
	EXPECT_OUT("perf_data_set mem\n", "PERF_DATA_SET OK\n");
	free_on_write = tq;
	cmd("perf_data bytes,allocs\n");
	CHECK(cellConsolePerfDataIncrementDataCounter(tq) == ERR(CELL_CONSOLE_EINVAL), "freed from the callback");
	EXPECT_OUT("perf_data_set_list\n", "PERF_DATA_SETS,1,dbl\n");

	CHECK(cellConsolePerfDataFree(td) == CELL_CONSOLE_OK, "free the last set");
	EXPECT_OUT("perf_list\n", "PERF_LIST\n");
	EXPECT_OUT("perf_data x\n", "PERF_DATA\n");
	EXPECT_OUT("perf_data_set_list\n", "PERF_DATA_SETS,0\n");
	cellConsoleConnectionRemove(conn);
	CHECK(allocs - frees == 5 * 4 + 5 * 0, "only the five command registrations remain (allocs %d, frees %d)", allocs,
	      frees);

	printf("libcontrol_console perf host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
