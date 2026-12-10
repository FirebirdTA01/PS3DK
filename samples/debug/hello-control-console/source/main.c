/* hello-control-console: the control console with one connection that writes
 * to the TTY and reads its input from a short script, so it runs with no host
 * attached.  Registers a command and a recurring task, polls, runs a batch,
 * then removes everything.  Prints CTLCON1_OK when every step checks out. */
#include <cell/control_console.h>

#include <stdio.h>
#include <string.h>

static int failures;
#define EXPECT(cond, what)                                                                                             \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("CTLCON1 FAIL: %s\n", what);                                                                        \
		}                                                                                                              \
	} while (0)

/* ---- a connection on the TTY with scripted input ---- */
typedef struct tty_conn {
	const char *const *script;
	int next;
	int writes, flushes;
	char line[128];
} tty_conn;

static void tty_write(void *priv, const char *buf, int len)
{
	tty_conn *t = priv;
	++t->writes;
	printf("  console> %.*s", len, buf);
}

static int tty_read_line(void *priv, char **buf)
{
	tty_conn *t = priv;
	const char *s = t->script[t->next];
	if (!s)
		return 0; /* nothing waiting */
	++t->next;
	snprintf(t->line, sizeof t->line, "%s", s);
	*buf = t->line;
	return (int)strlen(t->line);
}

static void tty_flush(void *priv) { ++((tty_conn *)priv)->flushes; }

/* ---- an application command: "score [add <n>]" ---- */
static int score;
static CellConsoleInputProcessorResult score_command(unsigned int conn, const char *input, void *priv, int cont)
{
	(void)priv, (void)cont;
	int n;
	if (sscanf(input, "score add %d", &n) == 1) {
		score += n;
		cellConsolePrintf(conn, "score is now %d\n", score);
	} else {
		cellConsolePrintf(conn, "score is %d\n", score);
	}
	return CELL_CONSOLE_INPUT_PROCESSED;
}

/* ---- a recurring task: counts the polls ---- */
static int frames;
static void frame_counter(void *priv) { ++*(int *)priv; }

int main(void)
{
	static const char *const script[] = {"help", "score add 5", "score add 7", "score", NULL};
	tty_conn tty = {script, 0, 0, 0, {0}};

	printf("CTLCON1 start\n");
	EXPECT(cellConsolePoll() == (unsigned int)CELL_CONSOLE_NOT_INITIALIZED, "Poll before init reports NOT_INITIALIZED");
	EXPECT(cellConsoleInit() == CELL_CONSOLE_OK, "Init");
	EXPECT(cellConsoleInitialized() == 1, "Initialized");

	unsigned int conn = cellConsoleConnectionAdd(&tty, tty_write, tty_read_line, tty_flush);
	EXPECT(conn == 0, "first connection is 0");
	EXPECT(tty.writes == 2, "greeting written");

	EXPECT(cellConsoleInputProcessorAdd("score", "Show or change the score", "score [add <n>]", NULL, score_command) ==
	           CELL_CONSOLE_OK,
	       "InputProcessorAdd");
	EXPECT(cellConsoleRecurringTaskAdd(&frames, frame_counter, 1) == CELL_CONSOLE_OK, "RecurringTaskAdd");

	/* the first poll runs the whole script; the rest only run the task */
	for (int frame = 0; frame < 3; ++frame)
		EXPECT(cellConsolePoll() == CELL_CONSOLE_OK, "Poll");
	EXPECT(tty.next == 4, "the script was read in the first poll");
	EXPECT(score == 12, "score commands ran");
	EXPECT(frames == 3, "the task ran once per poll");
	EXPECT(tty.flushes >= 2 + 3, "each poll flushed the connection");

	static const char batch[] = "score add 30\nscore\n";
	EXPECT(cellConsoleProcessBatch(conn, batch, (int)(sizeof batch - 1)) == 2, "ProcessBatch ran two lines");
	EXPECT(score == 42, "batch changed the score");

	EXPECT(cellConsolePrintf(conn, "bye after %d frames\n", frames) == CELL_CONSOLE_OK, "Printf");
	EXPECT(cellConsoleFlush(conn) == CELL_CONSOLE_OK, "Flush");

	EXPECT(cellConsoleRecurringTaskRemove(&frames, frame_counter) == CELL_CONSOLE_OK, "RecurringTaskRemove");
	EXPECT(cellConsoleInputProcessorRemove(NULL, "score") == CELL_CONSOLE_OK, "InputProcessorRemove");
	EXPECT(cellConsoleConnectionRemove(conn) == CELL_CONSOLE_OK, "ConnectionRemove");
	EXPECT(cellConsoleConnectionRemove(conn) == (unsigned int)CELL_CONSOLE_EINVAL, "removing twice reports EINVAL");

	if (failures == 0)
		printf("CTLCON1_OK\n");
	else
		printf("CTLCON1_FAILED %d\n", failures);
	return failures ? 1 : 0;
}
