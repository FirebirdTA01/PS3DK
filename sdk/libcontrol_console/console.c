/* libcontrol_console: connections, output, command dispatch and recurring
 * tasks.  See <cell/control_console.h> and docs/sdk/libcontrol_console.md. */
#include <cell/control_console.h>

#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __PPU__
#include <sys/timer.h>
#endif

#define CC_RESULT(code) ((unsigned int)(code))
#define CC_KEYWORD_WIDTH 16   /* "help" pads keywords to this width */
#define CC_PRINTF_STACK 256   /* longer output is formatted into a heap buffer */

typedef struct cc_connection {
	int used;
	void *priv;
	CellConsoleWrite write;
	CellConsoleReadLine read_line;
	CellConsoleFlush flush;
	unsigned int compatibility;
	struct cc_processor *continuation; /* processor waiting for this connection's next line */
} cc_connection;

typedef struct cc_processor {
	struct cc_processor *next;
	CellConsoleInputProcessor func;
	void *priv;
	char *keyword;
	char *description;
	char *usage;
} cc_processor;

typedef struct cc_task {
	struct cc_task *next;
	CellConsoleRecurringTask func;
	void *priv;
	int period;
} cc_task;

typedef enum cc_run_state { CC_RUNNING = 0, CC_PAUSED, CC_STEPPING } cc_run_state;

static struct {
	int initialized;
	CellConsoleCustomMemalign memalign_fn;
	CellConsoleCustomFree free_fn;
	cc_connection connections[CELL_CONSOLE_MAX_CONNECTIONS];
	cc_processor *processors; /* registration order */
	cc_task *tasks;           /* registration order */
	cc_run_state run_state;
} cc;

/* ---- allocation ------------------------------------------------------------------------ */
static void *cc_default_memalign(size_t align, size_t size) { return memalign(align ? align : 1, size); }
static void cc_default_free(void *p) { free(p); }

void *cellConsoleMemalign(size_t uiAlign, size_t uiSize)
{
	CellConsoleCustomMemalign fn = cc.memalign_fn ? cc.memalign_fn : cc_default_memalign;
	return fn(uiAlign, uiSize);
}

void cellConsoleFree(void *pvAddress)
{
	if (!pvAddress)
		return;
	CellConsoleCustomFree fn = cc.free_fn ? cc.free_fn : cc_default_free;
	fn(pvAddress);
}

static char *cc_strdup(const char *s)
{
	size_t n = strlen(s ? s : "") + 1;
	char *d = cellConsoleMemalign(1, n);
	if (d)
		memcpy(d, s ? s : "", n);
	return d;
}

/* ---- lifecycle ----------------------------------------------------------------------- */
unsigned int cellConsoleInitWithAllocator(CellConsoleCustomMemalign memalignFunc, CellConsoleCustomFree freeFunc)
{
	if (cc.initialized)
		return CELL_CONSOLE_OK;
	if ((memalignFunc == NULL) != (freeFunc == NULL))
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	memset(&cc, 0, sizeof cc);
	cc.memalign_fn = memalignFunc;
	cc.free_fn = freeFunc;
	cc.initialized = 1;
	return CELL_CONSOLE_OK;
}

unsigned int cellConsoleInit(void) { return cellConsoleInitWithAllocator(NULL, NULL); }

int cellConsoleInitialized(void) { return cc.initialized ? 1 : 0; }

static cc_connection *cc_conn(unsigned int handle)
{
	if (handle >= CELL_CONSOLE_MAX_CONNECTIONS || !cc.connections[handle].used)
		return NULL;
	return &cc.connections[handle];
}

unsigned int cellConsoleGetCompatibility(unsigned int uiConnection)
{
	cc_connection *c = cc.initialized ? cc_conn(uiConnection) : NULL;
	return c ? c->compatibility : 0;
}

/* ---- output ---------------------------------------------------------------------------- */
static void cc_write(cc_connection *c, const char *s, size_t n)
{
	if (c->write && n)
		c->write(c->priv, s, (int)n);
}

static void cc_puts(cc_connection *c, const char *s) { cc_write(c, s, strlen(s)); }

static void cc_flush(cc_connection *c)
{
	if (c->flush)
		c->flush(c->priv);
}

static unsigned int cc_vprintf(cc_connection *c, const char *fmt, va_list ap)
{
	char stack[CC_PRINTF_STACK];
	va_list again;
	va_copy(again, ap);
	int n = vsnprintf(stack, sizeof stack, fmt, ap);
	if (n < 0) {
		va_end(again);
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	}
	if ((size_t)n < sizeof stack) {
		va_end(again);
		cc_write(c, stack, (size_t)n);
		return CELL_CONSOLE_OK;
	}
	char *heap = cellConsoleMemalign(1, (size_t)n + 1);
	if (!heap) {
		va_end(again);
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	}
	vsnprintf(heap, (size_t)n + 1, fmt, again);
	va_end(again);
	cc_write(c, heap, (size_t)n);
	cellConsoleFree(heap);
	return CELL_CONSOLE_OK;
}

static void cc_printf(cc_connection *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void cc_printf(cc_connection *c, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	cc_vprintf(c, fmt, ap);
	va_end(ap);
}

unsigned int cellConsolePrintf(unsigned int uiConnection, const char *pcFormat, ...)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	cc_connection *c = cc_conn(uiConnection);
	if (!c || !pcFormat)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	va_list ap;
	va_start(ap, pcFormat);
	unsigned int r = cc_vprintf(c, pcFormat, ap);
	va_end(ap);
	return r;
}

unsigned int cellConsoleFlush(unsigned int uiConnection)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	cc_connection *c = cc_conn(uiConnection);
	if (!c)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	cc_flush(c);
	return CELL_CONSOLE_OK;
}

/* ---- connections ------------------------------------------------------------------------- */
/* Hosts look for this marker line to know a new session started. */
#define CC_NEW_CONNECTION_MARKER "<NEW_CONSOLE_CONNECTION>\n"

unsigned int cellConsoleConnectionAdd(void *pvPrivateData, CellConsoleWrite writeFunc, CellConsoleReadLine readLineFunc,
                                      CellConsoleFlush flushFunc)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!writeFunc || !readLineFunc)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	for (unsigned int i = 0; i < CELL_CONSOLE_MAX_CONNECTIONS; ++i) {
		cc_connection *c = &cc.connections[i];
		if (c->used)
			continue;
		memset(c, 0, sizeof *c);
		c->used = 1;
		c->priv = pvPrivateData;
		c->write = writeFunc;
		c->read_line = readLineFunc;
		c->flush = flushFunc;
		cc_puts(c, CC_NEW_CONNECTION_MARKER);
		cc_flush(c);
		cc_puts(c, "Control console ready.\nType help for the command list.\n");
		cc_flush(c);
		return i;
	}
	return CC_RESULT(CELL_CONSOLE_ENOMEM);
}

unsigned int cellConsoleConnectionRemove(unsigned int uiConnection)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	cc_connection *c = cc_conn(uiConnection);
	if (!c)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	memset(c, 0, sizeof *c);
	return CELL_CONSOLE_OK;
}

/* ---- commands ------------------------------------------------------------------------------ */
unsigned int cellConsoleInputProcessorAdd(const char *pcKeyword, const char *pcDescription, const char *pcUsage,
                                          void *pvPrivateData, CellConsoleInputProcessor processorFunc)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!pcKeyword || !*pcKeyword || strchr(pcKeyword, ' ') || !processorFunc)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	cc_processor *p = cellConsoleMemalign(8, sizeof *p);
	if (!p)
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	memset(p, 0, sizeof *p);
	p->func = processorFunc;
	p->priv = pvPrivateData;
	p->keyword = cc_strdup(pcKeyword);
	p->description = cc_strdup(pcDescription);
	p->usage = cc_strdup(pcUsage);
	if (!p->keyword || !p->description || !p->usage) {
		cellConsoleFree(p->keyword);
		cellConsoleFree(p->description);
		cellConsoleFree(p->usage);
		cellConsoleFree(p);
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	}
	cc_processor **tail = &cc.processors;
	while (*tail)
		tail = &(*tail)->next;
	*tail = p;
	return CELL_CONSOLE_OK;
}

unsigned int cellConsoleInputProcessorRemove(void *pvPrivateData, const char *pcKeyword)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!pcKeyword)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	for (cc_processor **pp = &cc.processors; *pp; pp = &(*pp)->next) {
		cc_processor *p = *pp;
		if (p->priv != pvPrivateData || strcmp(p->keyword, pcKeyword) != 0)
			continue;
		*pp = p->next;
		for (unsigned int i = 0; i < CELL_CONSOLE_MAX_CONNECTIONS; ++i)
			if (cc.connections[i].continuation == p)
				cc.connections[i].continuation = NULL;
		cellConsoleFree(p->keyword);
		cellConsoleFree(p->description);
		cellConsoleFree(p->usage);
		cellConsoleFree(p);
		return CELL_CONSOLE_OK;
	}
	return CC_RESULT(CELL_CONSOLE_EINVAL);
}

unsigned int cellConsoleRecurringTaskAdd(void *pvPrivateData, CellConsoleRecurringTask taskFunc, int iPeriod)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!taskFunc)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	cc_task *t = cellConsoleMemalign(8, sizeof *t);
	if (!t)
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	t->next = NULL;
	t->func = taskFunc;
	t->priv = pvPrivateData;
	t->period = iPeriod;
	cc_task **tail = &cc.tasks;
	while (*tail)
		tail = &(*tail)->next;
	*tail = t;
	return CELL_CONSOLE_OK;
}

unsigned int cellConsoleRecurringTaskRemove(void *pvPrivateData, CellConsoleRecurringTask taskFunc)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	for (cc_task **pt = &cc.tasks; *pt; pt = &(*pt)->next) {
		cc_task *t = *pt;
		if (t->priv != pvPrivateData || t->func != taskFunc)
			continue;
		*pt = t->next;
		cellConsoleFree(t);
		return CELL_CONSOLE_OK;
	}
	return CC_RESULT(CELL_CONSOLE_EINVAL);
}

/* ---- built-in commands ------------------------------------------------------------------------ */
typedef struct cc_builtin {
	const char *keyword;
	const char *description;
	void (*run)(cc_connection *c, const char *args);
} cc_builtin;

static void cc_cmd_help(cc_connection *c, const char *args);
static void cc_cmd_dump_commands(cc_connection *c, const char *args);
static void cc_cmd_compatibility(cc_connection *c, const char *args);
static void cc_cmd_pause(cc_connection *c, const char *args) { (void)c, (void)args; cc.run_state = CC_PAUSED; }
static void cc_cmd_resume(cc_connection *c, const char *args) { (void)c, (void)args; cc.run_state = CC_RUNNING; }
static void cc_cmd_step(cc_connection *c, const char *args) { (void)c, (void)args; cc.run_state = CC_STEPPING; }

static const cc_builtin cc_builtins[] = {
	{"resume", "Let a paused application run on", cc_cmd_resume},
	{"step", "Run the application until its next console poll, then pause again", cc_cmd_step},
	{"pause", "Hold the application inside its console poll until resume or step", cc_cmd_pause},
	{"_compatibility", "Ask for a compatibility level: _compatibility <level>", cc_cmd_compatibility},
	{"_dump_commands", "List the commands for tools: keyword<TAB>description<TAB>usage", cc_cmd_dump_commands},
	{"help", "List the commands, or show one command's usage: help [command]", cc_cmd_help},
};
#define CC_BUILTIN_COUNT (sizeof cc_builtins / sizeof cc_builtins[0])

static void cc_cmd_help(cc_connection *c, const char *args)
{
	if (args && *args) {
		for (cc_processor *p = cc.processors; p; p = p->next)
			if (strcmp(p->keyword, args) == 0) {
				cc_printf(c, "%s\n", *p->usage ? p->usage : p->keyword);
				return;
			}
		for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i)
			if (strcmp(cc_builtins[i].keyword, args) == 0) {
				cc_printf(c, "%-*s %s\n", CC_KEYWORD_WIDTH, cc_builtins[i].keyword, cc_builtins[i].description);
				return;
			}
		cc_printf(c, "help: no command named '%s'\n", args);
		return;
	}
	for (cc_processor *p = cc.processors; p; p = p->next)
		cc_printf(c, "%-*s %s\n", CC_KEYWORD_WIDTH, p->keyword, p->description);
	for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i)
		cc_printf(c, "%-*s %s\n", CC_KEYWORD_WIDTH, cc_builtins[i].keyword, cc_builtins[i].description);
}

static void cc_cmd_dump_commands(cc_connection *c, const char *args)
{
	(void)args;
	for (cc_processor *p = cc.processors; p; p = p->next)
		cc_printf(c, "%s\t%s\t%s\n", p->keyword, p->description, p->usage);
	for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i)
		cc_printf(c, "%s\t%s\t%s\n", cc_builtins[i].keyword, cc_builtins[i].description, cc_builtins[i].keyword);
}

static void cc_cmd_compatibility(cc_connection *c, const char *args)
{
	char *end = NULL;
	unsigned long level = args ? strtoul(args, &end, 0) : 0;
	if (!args || end == args || (*end && *end != ' ')) {
		cc_puts(c, "usage: _compatibility <level>\n");
		return;
	}
	c->compatibility = (unsigned int)level;
	cc_printf(c, "compatibility %u\n", c->compatibility);
}

/* ---- dispatch ------------------------------------------------------------------------------------ */
/* Run one line (NUL-terminated, no line ending) from connection `handle`. */
static void cc_run_line(unsigned int handle, char *line)
{
	cc_connection *c = &cc.connections[handle];

	if (c->continuation) {
		cc_processor *p = c->continuation;
		c->continuation = NULL;
		if (p->func(handle, line, p->priv, 1) == CELL_CONSOLE_NEED_NEXT_INPUT)
			c->continuation = p;
		return;
	}

	const char *start = line;
	while (*start == ' ' || *start == '\t')
		++start;
	if (!*start)
		return;
	size_t word = strcspn(start, " \t");

	for (cc_processor *p = cc.processors; p; p = p->next) {
		if (strlen(p->keyword) != word || strncmp(p->keyword, start, word) != 0)
			continue;
		CellConsoleInputProcessorResult r = p->func(handle, start, p->priv, 0);
		if (r == CELL_CONSOLE_INPUT_NOT_PROCESSED)
			continue;
		if (r == CELL_CONSOLE_NEED_NEXT_INPUT)
			c->continuation = p;
		return;
	}

	const char *args = start + word;
	while (*args == ' ' || *args == '\t')
		++args;
	for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i) {
		if (strlen(cc_builtins[i].keyword) == word && strncmp(cc_builtins[i].keyword, start, word) == 0) {
			cc_builtins[i].run(c, args);
			return;
		}
	}
	cc_printf(c, "Unknown command '%.*s'. Type help for the command list.\n", (int)word, start);
}

/* Copy `len` bytes of input into a NUL-terminated line without its ending, then run it. */
static unsigned int cc_run_text(unsigned int handle, const char *text, size_t len)
{
	while (len && (text[len - 1] == '\n' || text[len - 1] == '\r'))
		--len;
	char *line = cellConsoleMemalign(1, len + 1);
	if (!line)
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	memcpy(line, text, len);
	line[len] = '\0';
	cc_run_line(handle, line);
	cellConsoleFree(line);
	return CELL_CONSOLE_OK;
}

static void cc_read_connections(void)
{
	for (unsigned int i = 0; i < CELL_CONSOLE_MAX_CONNECTIONS; ++i) {
		/* Re-check each time: a command may remove the connection. */
		while (cc.connections[i].used) {
			cc_connection *c = &cc.connections[i];
			char *buf = NULL;
			int n = c->read_line(c->priv, &buf);
			if (n <= 0 || !buf)
				break;
			if (cc_run_text(i, buf, (size_t)n) != CELL_CONSOLE_OK)
				break;
		}
		if (cc.connections[i].used)
			cc_flush(&cc.connections[i]);
	}
}

static void cc_idle(void)
{
#ifdef __PPU__
	sys_timer_usleep(1000);
#endif
}

unsigned int cellConsolePoll(void)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (cc.run_state == CC_STEPPING)
		cc.run_state = CC_PAUSED;
	cc_read_connections();
	/* Paused: stay here, serving the connections, until a host resumes or steps. */
	while (cc.run_state == CC_PAUSED) {
		cc_idle();
		cc_read_connections();
	}
	for (cc_task *t = cc.tasks, *next; t; t = next) {
		next = t->next; /* a task may remove itself */
		t->func(t->priv);
	}
	return CELL_CONSOLE_OK;
}

unsigned int cellConsoleProcessBatch(unsigned int uiConnection, const char *pcBatch, int iLength)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!cc_conn(uiConnection) || !pcBatch || iLength < 0)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	size_t len = (size_t)iLength;
	unsigned int lines = 0;
	size_t pos = 0;
	while (pos < len && cc_conn(uiConnection)) {
		size_t end = pos;
		while (end < len && pcBatch[end] != '\n' && pcBatch[end] != '\0')
			++end;
		const char *line = pcBatch + pos;
		size_t n = end - pos;
		size_t skip = 0;
		while (skip < n && (line[skip] == ' ' || line[skip] == '\t' || line[skip] == '\r'))
			++skip;
		if (skip < n) {
			unsigned int r = cc_run_text(uiConnection, line, n);
			if (r != CELL_CONSOLE_OK)
				return r;
			++lines;
		}
		if (end < len && pcBatch[end] == '\0')
			break;
		pos = end + 1;
	}
	return lines;
}
