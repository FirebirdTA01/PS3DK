/* Host test for libcontrol_console batch 1: lifecycle, connections, output,
 * command dispatch, built-in commands, recurring tasks and batches, through a
 * loopback connection.  Built and run by tests/sdk/libcontrol_console-test.sh. */
#include <cell/control_console.h>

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

/* ---- counting allocator ---- */
static int allocs, frees;
static size_t last_align;
static void *t_memalign(size_t align, size_t size)
{
	++allocs;
	last_align = align;
	return malloc(size ? size : 1);
}
static void t_free(void *p)
{
	++frees;
	free(p);
}

/* ---- loopback connection ---- */
typedef struct loop {
	char out[16384];
	size_t out_len;
	int writes, flushes;
	const char *lines[16];
	int nlines, next;
	char cur[256];
} loop;

static void l_write(void *priv, const char *buf, int len)
{
	loop *l = priv;
	++l->writes;
	if (l->out_len + (size_t)len < sizeof l->out) {
		memcpy(l->out + l->out_len, buf, (size_t)len);
		l->out_len += (size_t)len;
		l->out[l->out_len] = '\0';
	}
}
static int l_read(void *priv, char **buf)
{
	loop *l = priv;
	if (l->next >= l->nlines)
		return 0;
	if (!l->lines[l->next]) { /* end of this read pass */
		++l->next;
		return 0;
	}
	/* not NUL-terminated on purpose: pad with junk after the line */
	size_t n = strlen(l->lines[l->next]);
	memcpy(l->cur, l->lines[l->next++], n);
	memcpy(l->cur + n, "JUNK", 4);
	*buf = l->cur;
	return (int)n;
}
static void l_flush(void *priv) { ++((loop *)priv)->flushes; }
static void l_reset(loop *l)
{
	l->out_len = 0;
	l->out[0] = '\0';
	l->writes = l->flushes = 0;
	l->nlines = l->next = 0;
}
static void l_queue(loop *l, const char *line) { l->lines[l->nlines++] = line; }

/* ---- processors and tasks ---- */
static int proc_calls, proc_cont;
static unsigned int proc_conn;
static char proc_input[256];
static void *proc_priv;
static CellConsoleInputProcessorResult proc_result = CELL_CONSOLE_INPUT_PROCESSED;
static CellConsoleInputProcessorResult probe_proc(unsigned int conn, const char *input, void *priv, int cont)
{
	++proc_calls;
	proc_conn = conn;
	proc_priv = priv;
	proc_cont = cont;
	snprintf(proc_input, sizeof proc_input, "%s", input);
	return proc_result;
}
static int second_calls;
static CellConsoleInputProcessorResult second_proc(unsigned int conn, const char *input, void *priv, int cont)
{
	(void)conn, (void)input, (void)priv, (void)cont;
	++second_calls;
	return CELL_CONSOLE_INPUT_PROCESSED;
}
static int task_calls;
static void *task_priv;
static void probe_task(void *priv)
{
	++task_calls;
	task_priv = priv;
}
static int self_remove_calls;
static void self_remove_task(void *priv)
{
	++self_remove_calls;
	cellConsoleRecurringTaskRemove(priv, self_remove_task);
}

/* ---- callbacks that change the console while it is walking ---- */
static int victim_calls, after_calls;
static CellConsoleInputProcessorResult victim_proc(unsigned int conn, const char *input, void *priv, int cont)
{
	(void)conn, (void)input, (void)cont;
	++victim_calls;
	/* remove ourselves, then let the walk move on to the next processor */
	cellConsoleInputProcessorRemove(priv, "swap");
	return CELL_CONSOLE_INPUT_NOT_PROCESSED;
}
static CellConsoleInputProcessorResult after_proc(unsigned int conn, const char *input, void *priv, int cont)
{
	(void)conn, (void)input, (void)priv, (void)cont;
	++after_calls;
	return CELL_CONSOLE_INPUT_PROCESSED;
}
static int suicide_calls;
static CellConsoleInputProcessorResult suicide_proc(unsigned int conn, const char *input, void *priv, int cont)
{
	(void)conn, (void)input, (void)cont;
	++suicide_calls;
	cellConsoleInputProcessorRemove(priv, "once");
	return CELL_CONSOLE_NEED_NEXT_INPUT; /* asks for more after removing itself: must be ignored */
}
static int task_a_calls, task_b_calls;
static void task_b(void *priv) { (void)priv; ++task_b_calls; }
static void task_a(void *priv)
{
	(void)priv;
	++task_a_calls;
	cellConsoleRecurringTaskRemove((void *)0xB, task_b); /* remove the task after us */
}
/* a write callback that removes a processor while help walks the list */
static loop l_w;
static int w_removed;
static void remover_write(void *priv, const char *buf, int len)
{
	if (!w_removed && strstr(buf, "alpha") != NULL) {
		w_removed = 1;
		cellConsoleInputProcessorRemove((void *)0xA1, "beta");
	}
	l_write(priv, buf, len);
}
/* a processor that replaces its own connection with a new one in the same slot */
static loop l_old, l_new;
static unsigned int replaced_handle = 0xffffffffu;
static int replace_calls;
static CellConsoleInputProcessorResult replace_proc(unsigned int conn, const char *input, void *priv, int cont)
{
	(void)input, (void)priv;
	++replace_calls;
	if (cont)
		return CELL_CONSOLE_INPUT_PROCESSED;
	cellConsoleConnectionRemove(conn);
	replaced_handle = cellConsoleConnectionAdd(&l_new, l_write, l_read, l_flush);
	return CELL_CONSOLE_NEED_NEXT_INPUT;
}

int main(void)
{
	static loop l0, l1;
	char longtext[600];

	/* -- before init: everything reports NOT_INITIALIZED -- */
	CHECK(cellConsoleInitialized() == 0, "Initialized before init");
	CHECK(cellConsolePoll() == ERR(CELL_CONSOLE_NOT_INITIALIZED), "Poll before init");
	CHECK(cellConsolePrintf(0, "x\n") == ERR(CELL_CONSOLE_NOT_INITIALIZED), "Printf before init");
	CHECK(cellConsoleFlush(0) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "Flush before init");
	CHECK(cellConsoleConnectionAdd(&l0, l_write, l_read, l_flush) == ERR(CELL_CONSOLE_NOT_INITIALIZED),
	      "ConnectionAdd before init");
	CHECK(cellConsoleProcessBatch(0, "help\n", 5) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "ProcessBatch before init");
	CHECK(cellConsoleInputProcessorAdd("k", "d", "u", NULL, probe_proc) == ERR(CELL_CONSOLE_NOT_INITIALIZED),
	      "InputProcessorAdd before init");
	CHECK(l0.writes == 0, "no writes before init");
	CHECK(CELL_CONSOLE_NOT_INITIALIZED == -1 && CELL_CONSOLE_EINVAL == -2 && CELL_CONSOLE_ENOMEM == -3 &&
	          CELL_CONSOLE_IO_ERROR == -4 && CELL_CONSOLE_ERROR_BASE == -16,
	      "error code values");
	CHECK(CELL_CONSOLE_INPUT_PROCESSED == 0 && CELL_CONSOLE_NEED_NEXT_INPUT == 1 && CELL_CONSOLE_INPUT_NOT_PROCESSED == 2,
	      "processor result values");

	/* -- init -- */
	CHECK(cellConsoleInitWithAllocator(t_memalign, NULL) == ERR(CELL_CONSOLE_EINVAL), "half an allocator refused");
	CHECK(cellConsoleInitialized() == 0, "still uninitialized after refusal");
	CHECK(cellConsoleInitWithAllocator(t_memalign, t_free) == CELL_CONSOLE_OK, "InitWithAllocator");
	CHECK(cellConsoleInitialized() == 1, "Initialized after init");
	CHECK(cellConsoleInit() == CELL_CONSOLE_OK, "second Init is OK");
	CHECK(cellConsoleInitWithAllocator(NULL, NULL) == CELL_CONSOLE_OK, "second InitWithAllocator is OK");
	CHECK(cellConsoleGetCompatibility(0) == 0 && cellConsoleGetCompatibility(1) == 0 &&
	          cellConsoleGetCompatibility(0xffffffffu) == 0,
	      "GetCompatibility with no connections");

	/* -- the custom allocator stays in force after the second init -- */
	int a0 = allocs, f0 = frees;
	void *m = cellConsoleMemalign(64, 100);
	CHECK(m != NULL && allocs == a0 + 1 && last_align == 64, "Memalign through the custom allocator (align 64)");
	cellConsoleFree(m);
	CHECK(frees == f0 + 1, "Free through the custom free");
	cellConsoleFree(NULL);
	CHECK(frees == f0 + 1, "Free(NULL) does nothing");

	/* -- connection: handle 0, marker line then greeting, each flushed -- */
	CHECK(cellConsoleConnectionAdd(&l0, NULL, l_read, l_flush) == ERR(CELL_CONSOLE_EINVAL), "ConnectionAdd needs write");
	CHECK(cellConsoleConnectionAdd(&l0, l_write, NULL, l_flush) == ERR(CELL_CONSOLE_EINVAL), "ConnectionAdd needs readLine");
	unsigned int c0 = cellConsoleConnectionAdd(&l0, l_write, l_read, l_flush);
	CHECK(c0 == 0, "first connection is 0 (got %u)", c0);
	CHECK(l0.writes == 2 && l0.flushes == 2, "greeting: 2 writes, 2 flushes (got %d, %d)", l0.writes, l0.flushes);
	CHECK(strncmp(l0.out, "<NEW_CONSOLE_CONNECTION>\n", 25) == 0, "marker line first: [%s]", l0.out);
	CHECK(strstr(l0.out, "help") != NULL, "greeting mentions help");

	/* -- Printf: one write, no flush; Flush: one flush -- */
	l_reset(&l0);
	CHECK(cellConsolePrintf(c0, "hello %d\n", 42) == CELL_CONSOLE_OK, "Printf");
	CHECK(l0.writes == 1 && l0.flushes == 0 && strcmp(l0.out, "hello 42\n") == 0, "Printf wrote [%s] w=%d f=%d", l0.out,
	      l0.writes, l0.flushes);
	CHECK(cellConsoleFlush(c0) == CELL_CONSOLE_OK && l0.flushes == 1, "Flush");
	CHECK(cellConsolePrintf(7, "x") == ERR(CELL_CONSOLE_EINVAL), "Printf to an unknown connection");
	CHECK(cellConsoleFlush(7) == ERR(CELL_CONSOLE_EINVAL), "Flush of an unknown connection");
	CHECK(cellConsolePrintf(c0, NULL) == ERR(CELL_CONSOLE_EINVAL), "Printf with no format");

	/* -- long Printf goes through a heap buffer, still one exact write, buffer freed -- */
	memset(longtext, 'a', sizeof longtext - 1);
	longtext[sizeof longtext - 1] = '\0';
	l_reset(&l0);
	a0 = allocs, f0 = frees;
	CHECK(cellConsolePrintf(c0, "[%s]", longtext) == CELL_CONSOLE_OK, "long Printf");
	CHECK(l0.writes == 1 && l0.out_len == sizeof longtext + 1 && l0.out[0] == '[' && l0.out[l0.out_len - 1] == ']',
	      "long Printf: one write of %zu bytes (got %d writes, %zu bytes)", sizeof longtext + 1, l0.writes, l0.out_len);
	CHECK(allocs - a0 == 1 && frees - f0 == 1, "long Printf allocates and frees one buffer");

	/* -- processor and task registration -- */
	CHECK(cellConsoleInputProcessorAdd("", "d", "u", NULL, probe_proc) == ERR(CELL_CONSOLE_EINVAL), "empty keyword");
	CHECK(cellConsoleInputProcessorAdd("two words", "d", "u", NULL, probe_proc) == ERR(CELL_CONSOLE_EINVAL),
	      "keyword with a space");
	CHECK(cellConsoleInputProcessorAdd("k", "d", "u", NULL, NULL) == ERR(CELL_CONSOLE_EINVAL), "no processor function");
	CHECK(cellConsoleInputProcessorAdd("probe", "probe processor", "probe <args>", (void *)0x1234, probe_proc) ==
	          CELL_CONSOLE_OK,
	      "InputProcessorAdd");
	CHECK(cellConsoleRecurringTaskAdd((void *)0x77, NULL, 2) == ERR(CELL_CONSOLE_EINVAL), "no task function");
	CHECK(cellConsoleRecurringTaskAdd((void *)0x77, probe_task, 2) == CELL_CONSOLE_OK, "RecurringTaskAdd");

	/* -- Poll: reads every waiting line, help lists the processor first, dispatches, flushes once, runs tasks once -- */
	l_reset(&l0);
	l_queue(&l0, "help");
	l_queue(&l0, "probe one two");
	CHECK(cellConsolePoll() == CELL_CONSOLE_OK, "Poll");
	CHECK(l0.next == 2, "Poll read both lines");
	CHECK(strncmp(l0.out, "probe            probe processor\n", 33) == 0, "help: processor first, padded: [%.40s]", l0.out);
	CHECK(strstr(l0.out, "\nhelp             ") != NULL && strstr(l0.out, "\npause            ") != NULL &&
	          strstr(l0.out, "\nresume           ") != NULL && strstr(l0.out, "\nstep             ") != NULL &&
	          strstr(l0.out, "\n_compatibility   ") != NULL && strstr(l0.out, "\n_dump_commands   ") != NULL,
	      "help lists the built-ins");
	CHECK(proc_calls == 1 && proc_conn == c0 && proc_priv == (void *)0x1234 && proc_cont == 0 &&
	          strcmp(proc_input, "probe one two") == 0,
	      "processor got (conn 0, whole line, priv, 0): calls=%d input=[%s]", proc_calls, proc_input);
	CHECK(l0.flushes == 1, "Poll flushes once (got %d)", l0.flushes);
	CHECK(task_calls == 1 && task_priv == (void *)0x77, "task ran once with its private data");
	for (int i = 0; i < 5; ++i)
		cellConsolePoll();
	CHECK(task_calls == 6, "task runs once per Poll (got %d)", task_calls);

	/* -- help <command> shows usage; unknown commands say so -- */
	l_reset(&l0);
	l_queue(&l0, "help probe");
	l_queue(&l0, "frobnicate now");
	cellConsolePoll();
	CHECK(strncmp(l0.out, "probe <args>\n", 13) == 0, "help probe shows usage: [%.20s]", l0.out);
	CHECK(strstr(l0.out, "Unrecognized command\n") != NULL, "unknown command reported: [%s]", l0.out);

	/* -- CRLF line endings and leading blanks; blank lines ignored -- */
	l_reset(&l0);
	proc_calls = 0;
	l_queue(&l0, "  probe crlf\r\n");
	l_queue(&l0, "   ");
	cellConsolePoll();
	CHECK(proc_calls == 1 && strcmp(proc_input, "probe crlf") == 0, "CRLF trimmed, leading blanks skipped: [%s]",
	      proc_input);
	CHECK(strstr(l0.out, "Unknown") == NULL, "blank line is not an unknown command");

	/* -- ProcessBatch: copies, runs each line, returns the count, frees the copy -- */
	l_reset(&l0);
	proc_calls = 0;
	a0 = allocs, f0 = frees;
	static const char batch[] = "probe batch\nhelp\n";
	unsigned int n = cellConsoleProcessBatch(c0, batch, (int)(sizeof batch - 1));
	CHECK(n == 2, "ProcessBatch ran 2 lines (got %u)", n);
	CHECK(proc_calls == 1 && strcmp(proc_input, "probe batch") == 0, "batch line reached the processor");
	CHECK(strstr(l0.out, "probe            probe processor\n") != NULL, "batch help ran");
	CHECK(allocs - a0 == frees - f0, "ProcessBatch frees what it allocates");
	CHECK(cellConsoleProcessBatch(c0, "probe a\n\n\nprobe b", 17) == 2, "blank batch lines are skipped, last line needs no newline");
	CHECK(cellConsoleProcessBatch(c0, "probe a\0probe b\n", 16) == 1, "a NUL ends the batch");
	CHECK(cellConsoleProcessBatch(9, "help\n", 5) == ERR(CELL_CONSOLE_EINVAL), "ProcessBatch on an unknown connection");
	CHECK(cellConsoleProcessBatch(c0, NULL, 5) == ERR(CELL_CONSOLE_EINVAL), "ProcessBatch with no text");
	CHECK(cellConsoleProcessBatch(c0, "help", -1) == ERR(CELL_CONSOLE_EINVAL), "ProcessBatch with a negative length");
	CHECK(cellConsoleProcessBatch(c0, "help", 0) == 0, "ProcessBatch of nothing runs 0 lines");

	/* -- NEED_NEXT_INPUT: the next line goes to the same processor with continuation 1 -- */
	proc_calls = 0;
	proc_result = CELL_CONSOLE_NEED_NEXT_INPUT;
	CHECK(cellConsoleProcessBatch(c0, "probe start\n", 12) == 1, "continuation start");
	proc_result = CELL_CONSOLE_INPUT_PROCESSED;
	l_reset(&l0);
	CHECK(cellConsoleProcessBatch(c0, "help\n", 5) == 1, "continuation line");
	CHECK(proc_calls == 2 && proc_cont == 1 && strcmp(proc_input, "help") == 0,
	      "continuation line went to the processor (calls=%d cont=%d input=[%s])", proc_calls, proc_cont, proc_input);
	CHECK(l0.out_len == 0, "continuation line did not run help");
	CHECK(cellConsoleProcessBatch(c0, "help\n", 5) == 1 && l0.out_len > 0, "after the continuation, help runs again");

	/* -- a continuation may ask for yet another line -- */
	proc_calls = 0;
	proc_result = CELL_CONSOLE_NEED_NEXT_INPUT;
	cellConsoleProcessBatch(c0, "probe chain\nsecond\n", 19);
	proc_result = CELL_CONSOLE_INPUT_PROCESSED;
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "third\n", 6);
	CHECK(proc_calls == 3 && proc_cont == 1 && strcmp(proc_input, "third") == 0,
	      "chained continuation reached the third line (calls=%d input=[%s])", proc_calls, proc_input);
	CHECK(strstr(l0.out, "Unknown") == NULL, "chained continuation line is not an unknown command");

	/* -- NOT_PROCESSED: offered to the next processor with the same keyword, else unknown -- */
	CHECK(cellConsoleInputProcessorAdd("probe", "second", "probe", (void *)0x2, second_proc) == CELL_CONSOLE_OK,
	      "second processor with the same keyword");
	proc_calls = second_calls = 0;
	proc_result = CELL_CONSOLE_INPUT_NOT_PROCESSED;
	cellConsoleProcessBatch(c0, "probe pass\n", 11);
	CHECK(proc_calls == 1 && second_calls == 1, "NOT_PROCESSED passed the line on (first=%d second=%d)", proc_calls,
	      second_calls);
	CHECK(cellConsoleInputProcessorRemove((void *)0x2, "probe") == CELL_CONSOLE_OK, "remove the second processor");
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "probe nobody\n", 13);
	CHECK(strstr(l0.out, "Unrecognized command\n") != NULL, "a line nobody processed is reported");
	proc_result = CELL_CONSOLE_INPUT_PROCESSED;

	/* -- _compatibility sets the connection's level -- */
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "_compatibility 0x10000003\n", 26);
	CHECK(cellConsoleGetCompatibility(c0) == 0x10000003u && strstr(l0.out, "Compatibility set to 0x10000003\n"),
	      "GetCompatibility after _compatibility 0x10000003 (got 0x%x): [%s]", cellConsoleGetCompatibility(c0), l0.out);
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "_compatibility 0x10\n", 20);
	CHECK(cellConsoleGetCompatibility(c0) == 0x10000003u &&
	          strcmp(l0.out, "Compatibility must be at least 0x10000000\n") == 0,
	      "a level below 0x10000000 is refused: [%s]", l0.out);
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "_compatibility 268435459\n", 25);
	CHECK(cellConsoleGetCompatibility(c0) == 0x10000003u && strncmp(l0.out, "Usage: _compatibility 0xnnnnnnnn\n", 33) == 0,
	      "a level must be written in hexadecimal: [%s]", l0.out);
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "_compatibility 0x123456789\n", 27);
	CHECK(cellConsoleGetCompatibility(c0) == 0x10000003u && strncmp(l0.out, "Usage:", 6) == 0, "a level over 32 bits is refused");

	/* -- _dump_commands: one tab-separated record per command -- */
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "_dump_commands\n", 15);
	CHECK(strncmp(l0.out, "<COMMAND_DUMP_START>\nprobe\tprobe processor\tprobe <args>\n", 56) == 0,
	      "_dump_commands starts with its marker and a record: [%.60s]", l0.out);
	CHECK(strstr(l0.out, "\nset\tChange a variable: set <variable> <value>\t<string variable> <string value>\n") != NULL,
	      "built-in records carry their usage");
	CHECK(l0.out_len > 19 && strcmp(l0.out + l0.out_len - 19, "<COMMAND_DUMP_END>\n") == 0, "and ends with its marker");
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "_dump_commands | ,\n", 19);
	CHECK(strncmp(l0.out, "<COMMAND_DUMP_START>\nprobe|probe processor|probe <args>,", 56) == 0 &&
	          strstr(l0.out, ",help|") != NULL && l0.out_len > 20 &&
	          strcmp(l0.out + l0.out_len - 20, "\n<COMMAND_DUMP_END>\n") == 0,
	      "custom field and record delimiters: [%s]", l0.out);

	/* -- second connection gets handle 1 and its own compatibility -- */
	unsigned int c1 = cellConsoleConnectionAdd(&l1, l_write, l_read, l_flush);
	CHECK(c1 == 1, "second connection is 1 (got %u)", c1);
	CHECK(cellConsoleGetCompatibility(c1) == 0, "new connection starts at level 0");
	l_reset(&l1);
	l_queue(&l1, "probe from one");
	proc_calls = 0;
	cellConsolePoll();
	CHECK(proc_calls == 1 && proc_conn == c1, "input on connection 1 reports connection 1");

	/* -- pause holds Poll across read passes until resume -- */
	task_calls = 0;
	l_reset(&l0);
	l_queue(&l0, "pause");
	l_queue(&l0, NULL); /* the first pass ends here; Poll must read again */
	l_queue(&l0, "resume");
	cellConsolePoll();
	CHECK(l0.next == 3 && task_calls == 1, "pause held Poll until the later resume (read=%d tasks=%d)", l0.next, task_calls);

	/* -- pause / step / resume -- */
	task_calls = 0;
	l_reset(&l0);
	l_queue(&l0, "pause");
	l_queue(&l0, "step");
	cellConsolePoll(); /* paused, then stepped: returns and runs tasks */
	CHECK(task_calls == 1, "step lets this Poll finish (tasks=%d)", task_calls);
	l_reset(&l0);
	l_queue(&l0, "resume");
	cellConsolePoll(); /* stepping turns into paused at entry; the queued resume releases it */
	CHECK(l0.next == 1 && task_calls == 2, "next Poll paused until resume (read=%d tasks=%d)", l0.next, task_calls);
	l_reset(&l0);
	cellConsolePoll();
	CHECK(task_calls == 3, "running again after resume");

	/* -- a task may remove itself during Poll -- */
	CHECK(cellConsoleRecurringTaskAdd((void *)0x99, self_remove_task, 0) == CELL_CONSOLE_OK, "self-removing task");
	cellConsolePoll();
	cellConsolePoll();
	CHECK(self_remove_calls == 1, "self-removing task ran once (got %d)", self_remove_calls);

	/* -- a processor that removes itself mid-walk: the walk goes on safely -- */
	CHECK(cellConsoleInputProcessorAdd("swap", "victim", "swap", (void *)0x5, victim_proc) == CELL_CONSOLE_OK, "victim");
	CHECK(cellConsoleInputProcessorAdd("swap", "after", "swap", (void *)0x6, after_proc) == CELL_CONSOLE_OK, "after");
	int a1 = allocs, f1 = frees;
	cellConsoleProcessBatch(c0, "swap\nswap\n", 10);
	CHECK(victim_calls == 1 && after_calls == 2, "removed processor not called again; next one still reached (victim=%d after=%d)",
	      victim_calls, after_calls);
	CHECK(frees - f1 >= 4 && allocs - a1 >= 0, "the removed processor was freed once the walk ended");
	CHECK(cellConsoleInputProcessorRemove((void *)0x5, "swap") == ERR(CELL_CONSOLE_EINVAL), "victim already gone");
	CHECK(cellConsoleInputProcessorRemove((void *)0x6, "swap") == CELL_CONSOLE_OK, "remove after");

	/* -- a processor that removes itself and asks for the next line: no continuation is kept -- */
	CHECK(cellConsoleInputProcessorAdd("once", "suicide", "once", (void *)0x7, suicide_proc) == CELL_CONSOLE_OK, "suicide");
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "once\nhelp\n", 10);
	CHECK(suicide_calls == 1 && strstr(l0.out, "\nhelp             ") != NULL,
	      "after a self-removing processor the next line runs normally (calls=%d)", suicide_calls);

	/* -- a task that removes the task after it: that task does not run and nothing is used after free -- */
	CHECK(cellConsoleRecurringTaskAdd((void *)0xA, task_a, 0) == CELL_CONSOLE_OK, "task a");
	CHECK(cellConsoleRecurringTaskAdd((void *)0xB, task_b, 0) == CELL_CONSOLE_OK, "task b");
	cellConsolePoll();
	cellConsolePoll();
	CHECK(task_a_calls == 2 && task_b_calls == 0, "removed successor never ran (a=%d b=%d)", task_a_calls, task_b_calls);
	CHECK(cellConsoleRecurringTaskRemove((void *)0xB, task_b) == ERR(CELL_CONSOLE_EINVAL), "successor already gone");
	CHECK(cellConsoleRecurringTaskRemove((void *)0xA, task_a) == CELL_CONSOLE_OK, "remove task a");

	/* -- help walking the processors while a write callback removes one -- */
	CHECK(cellConsoleInputProcessorAdd("alpha", "alpha", "alpha", (void *)0xA1, after_proc) == CELL_CONSOLE_OK, "alpha");
	CHECK(cellConsoleInputProcessorAdd("beta", "beta", "beta", (void *)0xA1, after_proc) == CELL_CONSOLE_OK, "beta");
	unsigned int cw = cellConsoleConnectionAdd(&l_w, remover_write, l_read, l_flush);
	l_reset(&l_w);
	cellConsoleProcessBatch(cw, "help\n", 5);
	CHECK(w_removed && strstr(l_w.out, "beta") == NULL && strstr(l_w.out, "\nhelp             ") != NULL,
	      "help skipped the processor removed during its walk and finished: [%.60s]", l_w.out);
	CHECK(cellConsoleConnectionRemove(cw) == CELL_CONSOLE_OK, "remove the remover connection");
	CHECK(cellConsoleInputProcessorRemove((void *)0xA1, "alpha") == CELL_CONSOLE_OK, "remove alpha");

	/* -- a command replaces its own connection: no continuation or batch remainder leaks to the newcomer -- */
	CHECK(cellConsoleInputProcessorAdd("replace", "replace", "replace", NULL, replace_proc) == CELL_CONSOLE_OK, "replace");
	unsigned int cold = cellConsoleConnectionAdd(&l_old, l_write, l_read, l_flush);
	unsigned int ran = cellConsoleProcessBatch(cold, "replace\nhelp\nhelp\n", 18);
	CHECK(replaced_handle == cold, "the newcomer took the same slot (old %u new %u)", cold, replaced_handle);
	CHECK(ran == 1, "the batch stopped when its connection went away (ran %u)", ran);
	l_reset(&l_new);
	cellConsoleProcessBatch(replaced_handle, "help\n", 5);
	CHECK(replace_calls == 1 && strstr(l_new.out, "\nhelp             ") != NULL,
	      "the newcomer's first line was not taken as the old connection's continuation (calls=%d)", replace_calls);
	l_reset(&l_new);
	l_reset(&l_old);
	l_queue(&l_old, "replace");
	CHECK(cellConsoleConnectionRemove(replaced_handle) == CELL_CONSOLE_OK, "drop the newcomer");
	cold = cellConsoleConnectionAdd(&l_old, l_write, l_read, l_flush);
	l_reset(&l_old);
	l_queue(&l_old, "replace");
	l_queue(&l_old, "help"); /* must not be read through the old connection after it was replaced */
	cellConsolePoll();
	CHECK(replace_calls == 2 && l_old.next == 1, "Poll stopped reading the replaced connection (read %d)", l_old.next);
	CHECK(cellConsoleConnectionRemove(replaced_handle) == CELL_CONSOLE_OK, "remove the second newcomer");
	CHECK(cellConsoleInputProcessorRemove(NULL, "replace") == CELL_CONSOLE_OK, "remove replace");

	/* -- removal -- */
	CHECK(cellConsoleInputProcessorRemove((void *)0x9999, "probe") == ERR(CELL_CONSOLE_EINVAL),
	      "processor remove needs the matching private data");
	CHECK(cellConsoleInputProcessorRemove((void *)0x1234, "probe") == CELL_CONSOLE_OK, "InputProcessorRemove");
	CHECK(cellConsoleInputProcessorRemove((void *)0x1234, "probe") == ERR(CELL_CONSOLE_EINVAL), "removed twice");
	l_reset(&l0);
	cellConsoleProcessBatch(c0, "help\n", 5);
	CHECK(strstr(l0.out, "probe processor") == NULL, "help no longer lists the removed processor");
	CHECK(cellConsoleRecurringTaskRemove((void *)0x77, self_remove_task) == ERR(CELL_CONSOLE_EINVAL),
	      "task remove needs the matching function");
	CHECK(cellConsoleRecurringTaskRemove((void *)0x77, probe_task) == CELL_CONSOLE_OK, "RecurringTaskRemove");
	task_calls = 0;
	cellConsolePoll();
	CHECK(task_calls == 0, "removed task no longer runs");
	CHECK(cellConsoleConnectionRemove(c1) == CELL_CONSOLE_OK, "ConnectionRemove");
	CHECK(cellConsoleConnectionRemove(c1) == ERR(CELL_CONSOLE_EINVAL), "ConnectionRemove twice");
	CHECK(cellConsoleConnectionRemove(12345) == ERR(CELL_CONSOLE_EINVAL), "ConnectionRemove of an unknown handle");
	CHECK(cellConsolePrintf(c1, "x") == ERR(CELL_CONSOLE_EINVAL), "Printf to a removed connection");

	/* -- the connection table holds 16; a freed slot is reused -- */
	unsigned int handles[CELL_CONSOLE_MAX_CONNECTIONS];
	int added = 1; /* c0 */
	static loop extra[CELL_CONSOLE_MAX_CONNECTIONS];
	for (int i = 0; i < CELL_CONSOLE_MAX_CONNECTIONS - 1; ++i) {
		handles[i] = cellConsoleConnectionAdd(&extra[i], l_write, l_read, l_flush);
		if (handles[i] < CELL_CONSOLE_MAX_CONNECTIONS)
			++added;
	}
	CHECK(added == CELL_CONSOLE_MAX_CONNECTIONS, "16 connections fit (got %d)", added);
	CHECK(cellConsoleConnectionAdd(&l1, l_write, l_read, l_flush) == ERR(CELL_CONSOLE_ENOMEM), "17th connection refused");
	CHECK(cellConsoleConnectionRemove(handles[3]) == CELL_CONSOLE_OK, "free one slot");
	CHECK(cellConsoleConnectionAdd(&l1, l_write, l_read, l_flush) == handles[3], "freed slot reused");

	/* -- every allocation is freed once the registrations are gone -- */
	CHECK(allocs == frees, "no leaks: %d allocations, %d frees", allocs, frees);

	printf("libcontrol_console host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
