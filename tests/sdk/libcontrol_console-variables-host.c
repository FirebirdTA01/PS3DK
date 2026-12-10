/* Host test for libcontrol_console batch 2: the variable tracker (groups,
 * variables, print, set, _dump_variables, validators, removal), through a
 * loopback connection.  Built and run by tests/sdk/libcontrol_console-test.sh. */
#include <cell/control_console.h>
#include <cell/console/plugins/variable_tracker.h>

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

/* ---- loopback connection: output is collected, commands are run through ProcessBatch ---- */
static char out[65536];
static size_t out_len;
static void (*on_write)(const char *buf, int len);
static void l_write(void *priv, const char *buf, int len)
{
	(void)priv;
	if (on_write)
		on_write(buf, len);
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

/* ---- validators ---- */
static int val_calls, val_result = 1, val_type;
static CellConsoleVariableValueUnion val_value;
static void *val_addr, *val_priv;
static int probe_validator(CellConsoleVariableTypes type, CellConsoleVariableValueUnion value, void *addr, void *priv)
{
	++val_calls;
	val_type = (int)type;
	val_value = value;
	val_addr = addr;
	val_priv = priv;
	return val_result;
}
static int remover_validator(CellConsoleVariableTypes type, CellConsoleVariableValueUnion value, void *addr, void *priv)
{
	(void)type, (void)value, (void)priv;
	cellConsoleVariableRemove(addr); /* the variable goes away while set is using it */
	return 1;
}
static void *remove_on_write;
static void remover_write(const char *buf, int len)
{
	(void)len;
	if (remove_on_write && strstr(buf, "first")) {
		cellConsoleVariableRemove(remove_on_write);
		remove_on_write = NULL;
	}
}

static int8_t v_i8 = -5;
static uint8_t v_u8 = 200;
static int16_t v_i16 = -300;
static uint16_t v_u16 = 60000;
static int32_t v_i32 = -70000;
static uint32_t v_u32 = 4000000000u;
static int64_t v_i64 = -5000000000ll;
static uint64_t v_u64 = 10000000000000000000ull;
static float v_f = 1.5f;
static double v_d = 2.25;
static CellConsoleBoolean v_b = 1;
static char v_s[8] = "abc";
static int32_t v_dup = 1, v_ns = 7, v_val = 10, v_num = 5, v_unc = 3, v_gone = 1, v_first = 1, v_second = 2;

int main(void)
{
	/* -- before init -- */
	CHECK(cellConsoleVariableAddGroup("early") == ERR(CELL_CONSOLE_NOT_INITIALIZED), "AddGroup before init");
	CHECK(cellConsoleVariableAddInt32(0, "x", "d", &v_i32) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "AddInt32 before init");
	CHECK(cellConsoleVariableRemove(&v_i32) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "Remove before init");
	CHECK(CELL_CONSOLE_VARIABLE_INT8 == 0 && CELL_CONSOLE_VARIABLE_INT32 == 4 && CELL_CONSOLE_VARIABLE_FLOAT == 8 &&
	          CELL_CONSOLE_VARIABLE_BOOL == 10 && CELL_CONSOLE_VARIABLE_STRING == 11,
	      "type values");
	CHECK(sizeof(CellConsoleVariableValueUnion) == 8 && sizeof(CellConsoleVariableValidateNumericParam) == 24 &&
	          sizeof(CellConsoleBoolean) == 1,
	      "layouts");

	CHECK(cellConsoleInitWithAllocator(t_memalign, t_free) == CELL_CONSOLE_OK, "init");
	conn = cellConsoleConnectionAdd(NULL, l_write, l_read, NULL);
	CHECK(conn == 0, "connection");

	/* -- help lists the variable commands from the start -- */
	cmd("help\n");
	CHECK(strncmp(out, "_dump_variables  ", 17) == 0 && strstr(out, "\nset              ") && strstr(out, "\nprint            "),
	      "help lists _dump_variables, set, print: [%s]", out);

	/* -- groups: ids count up; a repeated name is a new group -- */
	unsigned int g = cellConsoleVariableAddGroup("grp");
	unsigned int g2 = cellConsoleVariableAddGroup("grp");
	unsigned int gn = cellConsoleVariableAddGroupWithNamespace("nsgrp", "myns");
	CHECK(g == 1 && g2 == 2 && gn == 3, "group ids 1, 2, 3 (got %u %u %u)", g, g2, gn);
	CHECK(cellConsoleVariableAddGroup("") == ERR(CELL_CONSOLE_EINVAL), "empty group name");

	/* -- variables: ids count up; duplicate names allowed; unknown group refused -- */
	CHECK(cellConsoleVariableAddInt8(g, "v_i8", "int8 var", &v_i8) == 1, "first variable id 1");
	cellConsoleVariableAddUInt8(g, "v_u8", "d", &v_u8);
	cellConsoleVariableAddInt16(g, "v_i16", "d", &v_i16);
	cellConsoleVariableAddUInt16(g, "v_u16", "d", &v_u16);
	cellConsoleVariableAddInt32(g, "v_i32", "d", &v_i32);
	cellConsoleVariableAddUInt32(g, "v_u32", "d", &v_u32);
	cellConsoleVariableAddInt64(g, "v_i64", "d", &v_i64);
	cellConsoleVariableAddUInt64(g, "v_u64", "d", &v_u64);
	cellConsoleVariableAddFloat(g, "v_f", "d", &v_f);
	cellConsoleVariableAddDouble(g, "v_d", "d", &v_d);
	cellConsoleVariableAddBool(g, "v_b", "d", &v_b);
	CHECK(cellConsoleVariableAddString(g, "v_s", "d", v_s, sizeof v_s) == 12, "twelfth variable id 12");
	CHECK(cellConsoleVariableAddInt32(g, "v_i32", "duplicate", &v_dup) == 13, "duplicate name accepted");
	CHECK(cellConsoleVariableAddInt32(0xdead, "x", "d", &v_dup) == ERR(CELL_CONSOLE_EINVAL), "unknown group");
	CHECK(cellConsoleVariableAddInt32(g, "two words", "d", &v_dup) == ERR(CELL_CONSOLE_EINVAL), "name with a space");
	CHECK(cellConsoleVariableAddInt32(g, "x", "d", NULL) == ERR(CELL_CONSOLE_EINVAL), "no storage");
	CHECK(cellConsoleVariableAddString(g, "x", "d", v_s, 0) == ERR(CELL_CONSOLE_EINVAL), "string with no capacity");
	CHECK(cellConsoleVariableAddInt32(gn, "v_ns", "namespaced", &v_ns) == 14, "namespaced variable");

	/* -- print: measured layout and value formats -- */
	cmd("print\n");
	static const char expect_print[] =
		"GROUP (uncategorized)\n--------------------\n\n"
		"GROUP grp\n--------------------\n"
		"(int8) v_i8: -5 (0xfb)\n"
		"(uint8) v_u8: 200 (0xc8)\n"
		"(int16) v_i16: -300 (0xfed4)\n"
		"(uint16) v_u16: 60000 (0xea60)\n"
		"(int32) v_i32: -70000 (0xfffeee90)\n"
		"(uint32) v_u32: 4000000000 (0xee6b2800)\n"
		"(int64) v_i64: -5000000000 (0xfffffffed5fa0e00)\n"
		"(uint64) v_u64: 10000000000000000000 (0x8ac7230489e80000)\n"
		"(float) v_f: 1.500000\n"
		"(double) v_d: 2.250000\n"
		"(bool) v_b: true\n"
		"(string) v_s: len=3.8 'abc'\n"
		"(int32) v_i32: 1 (0x00000001)\n"
		"\n"
		"GROUP grp\n--------------------\n\n"
		"GROUP nsgrp\n--------------------\n"
		"(int32) myns.v_ns: 7 (0x00000007)\n"
		"\n";
	CHECK(strcmp(out, expect_print) == 0, "print output:\n%s", out);

	/* -- print <name> and print <group> -- */
	cmd("print v_f\n");
	CHECK(strstr(out, "(float) v_f: 1.500000\n") && !strstr(out, "v_i8") && strstr(out, "GROUP nsgrp"),
	      "print v_f shows only v_f (headers stay): [%s]", out);
	cmd("print nsgrp\n");
	CHECK(strstr(out, "myns.v_ns") && !strstr(out, "v_i8"), "print nsgrp shows that group's variables");

	/* -- _dump_variables: measured record layout -- */
	cmd("_dump_variables\n");
	CHECK(strncmp(out, "<VARIABLE_DUMP_START>\ngrp\tv_i8\t\tint8\t\t-5\ngrp\tv_u8\t\tuint8\t\t200\n", 59) == 0,
	      "dump starts: [%.80s]", out);
	CHECK(strstr(out, "grp\tv_i32\t\tint\t\t-70000\n") && strstr(out, "grp\tv_u32\t\tuint\t\t4000000000\n") &&
	          strstr(out, "grp\tv_f\t\tfloat\t\t1.500000\n") && strstr(out, "grp\tv_b\t\tbool\t\ttrue\n") &&
	          strstr(out, "grp\tv_s\t\tstring\t\tabc\n") && strstr(out, "nsgrp\tmyns.v_ns\t\tint\t\t7\n"),
	      "dump records: [%s]", out);
	CHECK(strlen(out) > 20 && strcmp(out + strlen(out) - 20, "<VARIABLE_DUMP_END>\n") == 0, "dump ends with the end marker");

	/* -- set: every type -- */
	CHECK(*cmd("set v_i8 -100\n") == '\0' && v_i8 == -100, "set int8 is silent and stores");
	CHECK(strcmp(cmd("set v_i8 300\n"), "Invalid int8 value\n") == 0 && v_i8 == -100, "int8 out of range");
	CHECK(strcmp(cmd("set v_u8 -1\n"), "Invalid uint8 value\n") == 0 && v_u8 == 200, "uint8 negative");
	cmd("set v_u8 0xff\n");
	CHECK(v_u8 == 255, "uint8 hex");
	cmd("set v_i16 12345\n");
	CHECK(v_i16 == 12345, "int16");
	CHECK(strcmp(cmd("set v_u16 70000\n"), "Invalid uint16 value\n") == 0, "uint16 out of range");
	cmd("set v_i32 0x10\n");
	CHECK(v_i32 == 16, "int32 hex (sets the first variable of that name)");
	CHECK(v_dup == 1, "duplicate untouched");
	cmd("set v_u32 4294967295\n");
	CHECK(v_u32 == 4294967295u, "uint32 max");
	cmd("set v_i64 -9000000000\n");
	CHECK(v_i64 == -9000000000ll, "int64");
	cmd("set v_u64 18446744073709551615\n");
	CHECK(v_u64 == 18446744073709551615ull, "uint64 max");
	CHECK(strcmp(cmd("set v_u64 18446744073709551616\n"), "Invalid uint64 value\n") == 0, "uint64 overflow");
	CHECK(strcmp(cmd("set v_u64 -1\n"), "Invalid uint64 value\n") == 0, "uint64 refuses a sign");
	cmd("set v_f 3.25\n");
	CHECK(v_f == 3.25f, "float");
	cmd("set v_d 1e10\n");
	CHECK(v_d == 1e10, "double");
	CHECK(strcmp(cmd("set v_f abc\n"), "Invalid float value\n") == 0, "bad float");
	cmd("set v_b false\n");
	CHECK(v_b == 0, "bool false");
	cmd("set v_b 1\n");
	CHECK(v_b == 1, "bool 1");
	cmd("set v_b 0\n");
	CHECK(v_b == 0, "bool 0");
	cmd("set v_b TRUE\n");
	CHECK(v_b == 1, "bool TRUE");
	CHECK(strcmp(cmd("set v_b 2\n"), "Invalid bool value\n") == 0 && v_b == 1, "bool 2 refused");
	cmd("set v_s hello\n");
	CHECK(strcmp(v_s, "hello") == 0, "string");
	CHECK(strcmp(cmd("set v_s waytoolongforit\n"), "String value too large for capacity 8\n") == 0, "string too long");
	CHECK(strcmp(cmd("set v_s 12345678\n"), "String value too large for capacity 8\n") == 0, "8 characters need 9 bytes");
	cmd("set v_s two w\n");
	CHECK(strcmp(v_s, "two w") == 0, "string takes the rest of the line");
	CHECK(strcmp(cmd("set v_s two words\n"), "String value too large for capacity 8\n") == 0, "rest of the line counts");
	CHECK(strcmp(cmd("set v_i32 abc\n"), "Invalid int32 value\n") == 0, "bad int32");
	CHECK(strcmp(cmd("set v_i32 12abc\n"), "Invalid int32 value\n") == 0, "trailing junk");
	CHECK(strcmp(cmd("set nosuch 1\n"), "Unknown variable 'nosuch'\n") == 0, "unknown variable");
	CHECK(strcmp(cmd("set v_i32\n"), "Usage: set <var> value\n") == 0, "no value");
	CHECK(strcmp(cmd("set\n"), "Usage: set <var> value\n") == 0, "nothing");
	cmd("set myns.v_ns 9\n");
	CHECK(v_ns == 9, "namespaced variable by its full name");
	CHECK(strcmp(cmd("set v_ns 8\n"), "Unknown variable 'v_ns'\n") == 0 && v_ns == 9, "short name is unknown");

	/* -- validators: see the parsed value first; 0 refuses -- */
	CHECK(cellConsoleVariableAddValidatedInt32(g, "v_val", "validated", &v_val, probe_validator, (void *)0x99) > 0,
	      "validated add");
	val_result = 0;
	CHECK(strcmp(cmd("set v_val 20\n"), "Illegal int32 value\n") == 0 && v_val == 10, "validator 0 refuses");
	CHECK(val_calls == 1 && val_type == CELL_CONSOLE_VARIABLE_INT32 && val_value.i32 == 20 && val_addr == &v_val &&
	          val_priv == (void *)0x99,
	      "validator saw (type, new value, address, private data)");
	val_result = 1;
	CHECK(*cmd("set v_val 20\n") == '\0' && v_val == 20, "validator nonzero accepts");
	val_result = -1;
	cmd("set v_val 30\n");
	CHECK(v_val == 30, "any nonzero accepts");
	val_calls = 0;
	cmd("set v_val nope\n");
	CHECK(val_calls == 0, "an unparsable value never reaches the validator");

	/* -- the numeric validator (measured table) -- */
	CellConsoleVariableValidateNumericParam np;
	CellConsoleVariableValueUnion u;
	memset(&np, 0, sizeof np);
	np.m_min.i32 = 0, np.m_max.i32 = 100, np.m_multiple.i32 = 5;
	static const struct { int v, want; } ti[] = {{-1, 0}, {0, 1}, {5, 1}, {7, 0}, {100, 1}, {101, 0}, {50, 1}};
	for (unsigned i = 0; i < sizeof ti / sizeof ti[0]; ++i) {
		memset(&u, 0, sizeof u);
		u.i32 = ti[i].v;
		CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_INT32, u, NULL, &np) == ti[i].want,
		      "INT32 %d in [0,100] x5 -> %d", ti[i].v, ti[i].want);
	}
	np.m_multiple.i32 = 0;
	u.i32 = 7;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_INT32, u, NULL, &np) == 1, "multiple 0 = no check");
	memset(&np, 0, sizeof np);
	np.m_min.f = 0.0f, np.m_max.f = 1.0f, np.m_multiple.f = 0.25f;
	static const struct { float v; int want; } tf[] = {{-0.5f, 0}, {0.0f, 1}, {0.25f, 1}, {0.3f, 0}, {1.0f, 1}, {1.5f, 0}};
	for (unsigned i = 0; i < sizeof tf / sizeof tf[0]; ++i) {
		memset(&u, 0, sizeof u);
		u.f = tf[i].v;
		CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_FLOAT, u, NULL, &np) == tf[i].want,
		      "FLOAT %g in [0,1] x0.25 -> %d", (double)tf[i].v, tf[i].want);
	}
	memset(&np, 0, sizeof np);
	np.m_min.ui8 = 10, np.m_max.ui8 = 20;
	memset(&u, 0, sizeof u);
	u.ui8 = 15;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_UINT8, u, NULL, &np) == 1, "UINT8 15 in [10,20]");
	u.ui8 = 25;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_UINT8, u, NULL, &np) == 0, "UINT8 25 not in [10,20]");
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_STRING, u, NULL, &np) == 0, "STRING -> 0");
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_INT32, u, NULL, NULL) == 0, "NULL param -> 0");
	memset(&np, 0, sizeof np);
	np.m_min.i32 = 0, np.m_max.i32 = 100, np.m_multiple.i32 = 5;
	CHECK(cellConsoleVariableAddValidatedInt32(g, "v_num", "d", &v_num, cellConsoleVariableValidateNumeric, &np) > 0,
	      "numeric-validated add");
	cmd("set v_num 15\n");
	CHECK(v_num == 15, "numeric validator accepts 15");
	CHECK(strcmp(cmd("set v_num 17\n"), "Illegal int32 value\n") == 0 && v_num == 15, "17 is not a multiple of 5");
	CHECK(strcmp(cmd("set v_num 150\n"), "Illegal int32 value\n") == 0 && v_num == 15, "150 is out of range");

	/* -- review regressions: signed MIN % -1, huge float quotients, long strings, number grammar -- */
	memset(&np, 0, sizeof np);
	np.m_min.i32 = INT32_MIN, np.m_max.i32 = INT32_MAX, np.m_multiple.i32 = -1;
	memset(&u, 0, sizeof u);
	u.i32 = INT32_MIN;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_INT32, u, NULL, &np) == 1, "INT32_MIN is a multiple of -1");
	memset(&np, 0, sizeof np);
	np.m_min.i64 = INT64_MIN, np.m_max.i64 = INT64_MAX, np.m_multiple.i64 = -1;
	memset(&u, 0, sizeof u);
	u.i64 = INT64_MIN;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_INT64, u, NULL, &np) == 1, "INT64_MIN is a multiple of -1");
	np.m_multiple.i64 = 3;
	u.i64 = INT64_MIN;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_INT64, u, NULL, &np) == 0, "INT64_MIN is not a multiple of 3");
	memset(&np, 0, sizeof np);
	np.m_min.d = 0.0, np.m_max.d = 36893488147419103232.0 /* 2^65 */, np.m_multiple.d = 2.0;
	memset(&u, 0, sizeof u);
	u.d = 18446744073709551616.0; /* 2^64 */
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_DOUBLE, u, NULL, &np) == 1, "2^64 is a multiple of 2");
	np.m_multiple.d = 3.0;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_DOUBLE, u, NULL, &np) == 0, "2^64 is not a multiple of 3");
	{
		/* subnormal multiples: halving can round up there, doubling never does */
		const double tmin = 4.9406564584124654e-324; /* the smallest subnormal */
		static const int factors[] = {1, 2, 3, 7, 11, -3, -7, 1024};
		memset(&np, 0, sizeof np);
		np.m_min.d = -1.0, np.m_max.d = 1.0, np.m_multiple.d = tmin;
		for (unsigned i = 0; i < sizeof factors / sizeof factors[0]; ++i) {
			memset(&u, 0, sizeof u);
			u.d = factors[i] * tmin;
			CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_DOUBLE, u, NULL, &np) == 1,
			      "%d x DBL_TRUE_MIN is a multiple of DBL_TRUE_MIN", factors[i]);
		}
		np.m_multiple.d = 2 * tmin;
		u.d = 3 * tmin;
		CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_DOUBLE, u, NULL, &np) == 0,
		      "3 x DBL_TRUE_MIN is not a multiple of 2 x DBL_TRUE_MIN");
	}
	memset(&np, 0, sizeof np);
	np.m_min.ui32 = 0, np.m_max.ui32 = UINT32_MAX, np.m_multiple.ui32 = UINT32_MAX;
	memset(&u, 0, sizeof u);
	u.ui32 = 5;
	CHECK(cellConsoleVariableValidateNumeric(CELL_CONSOLE_VARIABLE_UINT32, u, NULL, &np) == 0,
	      "5 is not a multiple of UINT32_MAX (no -1 shortcut for unsigned)");

	static char v_long[512];
	static char long_cmd[400];
	CHECK(cellConsoleVariableAddString(g, "v_long", "d", v_long, sizeof v_long) > 0, "512-byte string");
	memcpy(long_cmd, "set v_long ", 11);
	memset(long_cmd + 11, 'x', 300);
	memcpy(long_cmd + 311, "\n", 2);
	CHECK(*cmd(long_cmd) == '\0' && strlen(v_long) == 300, "a 300-character value fits a 512-byte variable (got %zu)",
	      strlen(v_long));
	cmd("print v_long\n");
	CHECK(strstr(out, "len=300.512 '") && strstr(out, "xxx'\n") && strlen(out) > 300 + 40,
	      "print shows the whole 300-character value");
	cmd("_dump_variables\n");
	{
		const char *row = strstr(out, "\tv_long\t\tstring\t\t");
		size_t xs = 0;
		if (row)
			for (row += 17; row[xs] == 'x'; ++xs)
				;
		CHECK(xs == 300, "dump shows the whole value (%zu characters)", xs);
	}
	CHECK(cellConsoleVariableRemove(v_long) < 0x80000000u, "remove the long string");

	CHECK(strcmp(cmd("set v_u64 \f-1\n"), "Invalid uint64 value\n") == 0, "leading form feed before a sign is refused");
	CHECK(strcmp(cmd("set v_u32 \v7\n"), "Invalid uint32 value\n") == 0, "leading vertical tab is refused");
	CHECK(strcmp(cmd("set v_i32 \f5\n"), "Invalid int32 value\n") == 0, "signed: leading form feed refused");
	CHECK(strcmp(cmd("set v_f \f1.5\n"), "Invalid float value\n") == 0, "float: leading form feed refused");
	CHECK(strcmp(cmd("set v_i32 - 5\n"), "Invalid int32 value\n") == 0, "a sign must touch its digits");
	cmd("set v_f .5\n");
	CHECK(v_f == 0.5f, "float may start with a point");
	cmd("set v_i32 -0x20\n");
	CHECK(v_i32 == -32, "negative hexadecimal");

	/* -- group 0 is the uncategorized group -- */
	CHECK(cellConsoleVariableAddInt32(0, "v_unc", "d", &v_unc) > 0, "uncategorized variable");
	cmd("print v_unc\n");
	CHECK(strncmp(out, "GROUP (uncategorized)\n--------------------\n(int32) v_unc: 3 (0x00000003)\n\n", 74) == 0,
	      "uncategorized prints first: [%.80s]", out);

	/* -- callbacks may remove variables while the tracker uses them -- */
	CHECK(cellConsoleVariableAddValidatedInt32(g, "v_gone", "d", &v_gone, remover_validator, NULL) > 0, "remover add");
	cmd("set v_gone 5\n");
	CHECK(v_gone == 1, "a variable removed by its own validator is not written");
	CHECK(strcmp(cmd("set v_gone 6\n"), "Unknown variable 'v_gone'\n") == 0, "and is gone afterwards");
	unsigned int gw = cellConsoleVariableAddGroup("walk");
	cellConsoleVariableAddInt32(gw, "first", "d", &v_first);
	cellConsoleVariableAddInt32(gw, "second", "d", &v_second);
	remove_on_write = &v_second;
	on_write = remover_write;
	cmd("print walk\n");
	on_write = NULL;
	CHECK(strstr(out, "first") && !strstr(out, "second"), "print skipped a variable removed during its walk: [%s]", out);

	/* -- removal: returns how many variables remain -- */
	unsigned int before = cellConsoleVariableRemove(&v_first) + 1;
	CHECK(before > 1, "Remove returns the remaining count");
	CHECK(cellConsoleVariableRemove(&v_first) == ERR(CELL_CONSOLE_EINVAL), "removed twice");
	CHECK(cellConsoleVariableRemove((void *)0x1) == ERR(CELL_CONSOLE_EINVAL), "unknown address");
	CHECK(cellConsoleVariableRemoveGroup(gn) == ERR(CELL_CONSOLE_EINVAL), "a group with variables is not removed");
	CHECK(cellConsoleVariableRemove(&v_ns) == before - 2, "count goes down by one");
	CHECK(cellConsoleVariableRemoveGroup(gn) == CELL_CONSOLE_OK, "empty group removed");
	CHECK(cellConsoleVariableRemoveGroup(gn) == ERR(CELL_CONSOLE_EINVAL), "group removed twice");
	CHECK(cellConsoleVariableRemoveGroup(0) == ERR(CELL_CONSOLE_EINVAL), "the uncategorized group stays");
	cmd("print\n");
	CHECK(!strstr(out, "nsgrp"), "removed group no longer printed");

	/* -- limits: 1024 variables -- */
	static int32_t many[CELL_CONSOLE_MAX_VARIABLES];
	char name[32];
	unsigned int n_ok = 0, last = 0;
	for (int i = 0; i < CELL_CONSOLE_MAX_VARIABLES; ++i) {
		snprintf(name, sizeof name, "m%d", i);
		last = cellConsoleVariableAddInt32(gw, name, "d", &many[i]);
		if (last < 0x80000000u)
			++n_ok;
	}
	CHECK(last == ERR(CELL_CONSOLE_ENOMEM) && n_ok < CELL_CONSOLE_MAX_VARIABLES, "the table stops at 1024 (ok %u)", n_ok);
	for (int i = 0; i < CELL_CONSOLE_MAX_VARIABLES; ++i)
		cellConsoleVariableRemove(&many[i]);

	/* -- everything removed: nothing leaks -- */
	void *all[] = {&v_i8, &v_u8, &v_i16, &v_u16, &v_i32, &v_u32, &v_i64, &v_u64, &v_f, &v_d, &v_b, v_s, &v_dup,
	               &v_val, &v_num, &v_unc, &v_gone};
	for (unsigned i = 0; i < sizeof all / sizeof all[0]; ++i)
		cellConsoleVariableRemove(all[i]);
	cellConsoleVariableRemoveGroup(g);
	cellConsoleVariableRemoveGroup(g2);
	cellConsoleVariableRemoveGroup(gw);
	cellConsoleConnectionRemove(conn);
	CHECK(allocs == frees, "no leaks: %d allocations, %d frees", allocs, frees);

	printf("libcontrol_console variables host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
