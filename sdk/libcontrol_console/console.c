/* libcontrol_console: connections, output, command dispatch and recurring
 * tasks.  See <cell/control_console.h> and docs/sdk/libcontrol_console.md.
 *
 * Ownership while user callbacks run.  Any application callback (a
 * connection's write/readLine/flush, an input processor, a recurring task) may
 * call back into the console and add or remove connections, processors or
 * tasks.  So:
 *  - While any callback section is active (cc.busy > 0), removing a processor
 *    or task only marks it dead; walks skip dead entries; the entries are
 *    freed when the outermost section ends.
 *  - Every connection slot carries a generation, bumped when a connection is
 *    added.  Code that keeps a slot across a callback also keeps the
 *    generation and stops (or drops output) once the slot no longer holds the
 *    same connection. */
#include <cell/control_console.h>

#include "console_internal.h"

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

typedef struct cc_processor {
	struct cc_processor *next;
	CellConsoleInputProcessor func;
	void *priv;
	char *keyword;
	char *description;
	char *usage;
	int dead;
} cc_processor;

typedef struct cc_task {
	struct cc_task *next;
	CellConsoleRecurringTask func;
	void *priv;
	int period;
	int dead;
} cc_task;

typedef struct cc_connection {
	int used;
	unsigned int generation;
	void *priv;
	CellConsoleWrite write;
	CellConsoleReadLine read_line;
	CellConsoleFlush flush;
	unsigned int compatibility;
	cc_processor *continuation; /* processor waiting for this connection's next line */
} cc_connection;

typedef enum cc_run_state { CC_RUNNING = 0, CC_PAUSED, CC_STEPPING } cc_run_state;

static struct {
	int initialized;
	CellConsoleCustomMemalign memalign_fn;
	CellConsoleCustomFree free_fn;
	cc_connection connections[CELL_CONSOLE_MAX_CONNECTIONS];
	unsigned int generations[CELL_CONSOLE_MAX_CONNECTIONS]; /* survive removal so a reused slot gets a new one */
	cc_processor *processors; /* registration order */
	cc_task *tasks;           /* registration order */
	cc_run_state run_state;
	int busy;      /* depth of active callback sections */
	int has_dead;  /* dead entries are waiting to be freed */
} cc;

/* Plugin hooks (console_internal.h). */
static void (*cc_pause_service)(void *);
static void *cc_pause_service_priv;
static void (*cc_remove_hook)(void *);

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

static void cc_free_processor(cc_processor *p)
{
	cellConsoleFree(p->keyword);
	cellConsoleFree(p->description);
	cellConsoleFree(p->usage);
	cellConsoleFree(p);
}

/* ---- callback sections and deferred reclamation ---------------------------------------------- */
void cc_enter(void) { ++cc.busy; }
int cc_busy(void) { return cc.busy; }
int cc_initialized(void) { return cc.initialized; }

void cc_leave(void)
{
	if (--cc.busy > 0)
		return;
	ccv_sweep();
	ccp_sweep();
	if (!cc.has_dead)
		return;
	cc.has_dead = 0;
	for (cc_processor **pp = &cc.processors; *pp;) {
		cc_processor *p = *pp;
		if (p->dead) {
			*pp = p->next;
			cc_free_processor(p);
		} else {
			pp = &p->next;
		}
	}
	for (cc_task **pt = &cc.tasks; *pt;) {
		cc_task *t = *pt;
		if (t->dead) {
			*pt = t->next;
			cellConsoleFree(t);
		} else {
			pt = &t->next;
		}
	}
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

cc_ref cc_ref_now(unsigned int handle)
{
	cc_ref r = {handle, handle < CELL_CONSOLE_MAX_CONNECTIONS ? cc.connections[handle].generation : 0};
	return r;
}

static cc_ref cc_ref_of(unsigned int handle)
{
	cc_ref r = {handle, cc.connections[handle].generation};
	return r;
}

/* The connection `r` names, or NULL once it was removed or its slot reused. */
static cc_connection *cc_live(cc_ref r)
{
	cc_connection *c = cc_conn(r.handle);
	return c && c->generation == r.generation ? c : NULL;
}

unsigned int cellConsoleGetCompatibility(unsigned int uiConnection)
{
	cc_connection *c = cc.initialized ? cc_conn(uiConnection) : NULL;
	return c ? c->compatibility : 0;
}

/* ---- output ---------------------------------------------------------------------------- */
void cc_write(cc_ref r, const char *s, size_t n)
{
	cc_connection *c = cc_live(r);
	if (!c || !n)
		return;
	CellConsoleWrite fn = c->write;
	void *priv = c->priv;
	cc_enter();
	fn(priv, s, (int)n);
	cc_leave();
}

void cc_puts(cc_ref r, const char *s) { cc_write(r, s, strlen(s)); }

static void cc_flush(cc_ref r)
{
	cc_connection *c = cc_live(r);
	if (!c || !c->flush)
		return;
	CellConsoleFlush fn = c->flush;
	void *priv = c->priv;
	cc_enter();
	fn(priv);
	cc_leave();
}

static unsigned int cc_vprintf(cc_ref r, const char *fmt, va_list ap)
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
		cc_write(r, stack, (size_t)n);
		return CELL_CONSOLE_OK;
	}
	char *heap = cellConsoleMemalign(1, (size_t)n + 1);
	if (!heap) {
		va_end(again);
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	}
	vsnprintf(heap, (size_t)n + 1, fmt, again);
	va_end(again);
	cc_write(r, heap, (size_t)n);
	cellConsoleFree(heap);
	return CELL_CONSOLE_OK;
}

void cc_printf(cc_ref r, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	cc_vprintf(r, fmt, ap);
	va_end(ap);
}

unsigned int cellConsolePrintf(unsigned int uiConnection, const char *pcFormat, ...)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!cc_conn(uiConnection) || !pcFormat)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	va_list ap;
	va_start(ap, pcFormat);
	unsigned int r = cc_vprintf(cc_ref_of(uiConnection), pcFormat, ap);
	va_end(ap);
	return r;
}

unsigned int cellConsoleFlush(unsigned int uiConnection)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!cc_conn(uiConnection))
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	cc_flush(cc_ref_of(uiConnection));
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
		c->generation = ++cc.generations[i];
		c->priv = pvPrivateData;
		c->write = writeFunc;
		c->read_line = readLineFunc;
		c->flush = flushFunc;
		cc_ref r = cc_ref_of(i);
		cc_puts(r, CC_NEW_CONNECTION_MARKER);
		cc_flush(r);
		cc_puts(r, "Control console ready.\nType help for the command list.\n");
		cc_flush(r);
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
	void *priv = c->priv;
	memset(c, 0, sizeof *c);
	if (cc_remove_hook)
		cc_remove_hook(priv); /* the slot is already free: a new connection may take it */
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
		cc_free_processor(p);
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
		if (p->dead || p->priv != pvPrivateData || strcmp(p->keyword, pcKeyword) != 0)
			continue;
		for (unsigned int i = 0; i < CELL_CONSOLE_MAX_CONNECTIONS; ++i)
			if (cc.connections[i].continuation == p)
				cc.connections[i].continuation = NULL;
		if (cc.busy) {
			p->dead = 1; /* a walk may still hold it: free when the callbacks return */
			cc.has_dead = 1;
		} else {
			*pp = p->next;
			cc_free_processor(p);
		}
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
	memset(t, 0, sizeof *t);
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
		if (t->dead || t->priv != pvPrivateData || t->func != taskFunc)
			continue;
		if (cc.busy) {
			t->dead = 1;
			cc.has_dead = 1;
		} else {
			*pt = t->next;
			cellConsoleFree(t);
		}
		return CELL_CONSOLE_OK;
	}
	return CC_RESULT(CELL_CONSOLE_EINVAL);
}

/* ---- built-in commands ------------------------------------------------------------------------ */
typedef struct cc_builtin {
	const char *keyword;
	const char *description;
	const char *usage; /* argument syntax for tools (_dump_commands) */
	void (*run)(cc_ref r, const char *args);
} cc_builtin;

static void cc_cmd_help(cc_ref r, const char *args);
static void cc_cmd_dump_commands(cc_ref r, const char *args);
static void cc_cmd_compatibility(cc_ref r, const char *args);
static void cc_cmd_pause(cc_ref r, const char *args) { (void)r, (void)args; cc.run_state = CC_PAUSED; }
static void cc_cmd_resume(cc_ref r, const char *args) { (void)r, (void)args; cc.run_state = CC_RUNNING; }
static void cc_cmd_step(cc_ref r, const char *args) { (void)r, (void)args; cc.run_state = CC_STEPPING; }

static const cc_builtin cc_builtins[] = {
	{"_dump_variables", "List the variables for tools", "[char field-delimiter] [char record-delimiter]", ccv_cmd_dump},
	{"set", "Change a variable: set <variable> <value>", "<string variable> <string value>", ccv_cmd_set},
	{"print", "Show the variables, or only those named or in a group: print [name]", "[string name]", ccv_cmd_print},
	{"resume", "Let a paused application run on", "", cc_cmd_resume},
	{"step", "Run the application until its next console poll, then pause again", "", cc_cmd_step},
	{"pause", "Hold the application inside its console poll until resume or step", "", cc_cmd_pause},
	{"_compatibility", "Ask for a compatibility level: _compatibility 0xNNNNNNNN", "[string 0xHEXVERSION]",
	 cc_cmd_compatibility},
	{"_dump_commands", "List the commands for tools", "[char field-delimiter] [char record-delimiter]",
	 cc_cmd_dump_commands},
	{"help", "List the commands, or show one command's usage: help [command]", "[string command]", cc_cmd_help},
};
#define CC_BUILTIN_COUNT (sizeof cc_builtins / sizeof cc_builtins[0])

/* The walks below write through the connection's callback, which may remove
 * processors (deferred while busy) or the connection itself (then cc_write
 * drops the output). */
static void cc_cmd_help(cc_ref r, const char *args)
{
	if (args && *args) {
		for (cc_processor *p = cc.processors; p; p = p->next)
			if (!p->dead && strcmp(p->keyword, args) == 0) {
				cc_printf(r, "%s\n", *p->usage ? p->usage : p->keyword);
				return;
			}
		for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i)
			if (strcmp(cc_builtins[i].keyword, args) == 0) {
				cc_printf(r, "%-*s %s\n", CC_KEYWORD_WIDTH, cc_builtins[i].keyword, cc_builtins[i].description);
				return;
			}
		cc_printf(r, "help: no command named '%s'\n", args);
		return;
	}
	for (cc_processor *p = cc.processors; p; p = p->next)
		if (!p->dead)
			cc_printf(r, "%-*s %s\n", CC_KEYWORD_WIDTH, p->keyword, p->description);
	for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i)
		cc_printf(r, "%-*s %s\n", CC_KEYWORD_WIDTH, cc_builtins[i].keyword, cc_builtins[i].description);
}

void cc_delimiters(const char *args, char *field, char *record)
{
	*field = '\t';
	*record = '\n';
	if (!args)
		return;
	while (*args == ' ' || *args == '\t')
		++args;
	if (!*args)
		return;
	*field = *args++;
	while (*args == ' ' || *args == '\t')
		++args;
	if (*args)
		*record = *args;
}

static void cc_cmd_dump_commands(cc_ref r, const char *args)
{
	char f, rec;
	cc_delimiters(args, &f, &rec);
	cc_puts(r, "<COMMAND_DUMP_START>\n");
	for (cc_processor *p = cc.processors; p; p = p->next)
		if (!p->dead)
			cc_printf(r, "%s%c%s%c%s%c", p->keyword, f, p->description, f, p->usage, rec);
	for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i)
		cc_printf(r, "%s%c%s%c%s%c", cc_builtins[i].keyword, f, cc_builtins[i].description, f, cc_builtins[i].usage,
		          rec);
	if (rec != '\n')
		cc_puts(r, "\n");
	cc_puts(r, "<COMMAND_DUMP_END>\n");
}

#define CC_MIN_COMPATIBILITY 0x10000000u

static void cc_cmd_compatibility(cc_ref r, const char *args)
{
	char *end = NULL;
	unsigned long level = 0;
	int ok = args && args[0] == '0' && (args[1] == 'x' || args[1] == 'X') && args[2] != '-' && args[2] != '+';
	if (ok) {
		level = strtoul(args + 2, &end, 16);
		ok = end != args + 2 && (!*end || *end == ' ') && level <= 0xFFFFFFFFul;
	}
	if (!ok) {
		cc_puts(r, "Usage: _compatibility 0xnnnnnnnn\nWhere the compatibility version is at least 0x10000000\n");
		return;
	}
	if (level < CC_MIN_COMPATIBILITY) {
		cc_puts(r, "Compatibility must be at least 0x10000000\n");
		return;
	}
	cc_connection *c = cc_live(r);
	if (!c)
		return;
	c->compatibility = (unsigned int)level;
	cc_printf(r, "Compatibility set to 0x%08x\n", c->compatibility);
}

/* ---- dispatch ------------------------------------------------------------------------------------ */
/* Run one line (NUL-terminated, no line ending) from connection `r`.  Runs
 * inside a callback section (the caller holds cc_enter). */
static void cc_run_line(cc_ref r, char *line)
{
	cc_connection *c = cc_live(r);
	if (!c)
		return;

	if (c->continuation) {
		cc_processor *p = c->continuation;
		c->continuation = NULL;
		CellConsoleInputProcessorResult res = p->func(r.handle, line, p->priv, 1);
		c = cc_live(r);
		if (c && !p->dead && res == CELL_CONSOLE_NEED_NEXT_INPUT)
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
		if (p->dead || strlen(p->keyword) != word || strncmp(p->keyword, start, word) != 0)
			continue;
		CellConsoleInputProcessorResult res = p->func(r.handle, start, p->priv, 0);
		c = cc_live(r);
		if (!c)
			return; /* the connection went away: nothing more to do for this line */
		if (res == CELL_CONSOLE_INPUT_NOT_PROCESSED)
			continue;
		if (res == CELL_CONSOLE_NEED_NEXT_INPUT && !p->dead)
			c->continuation = p;
		return;
	}

	const char *args = start + word;
	while (*args == ' ' || *args == '\t')
		++args;
	for (size_t i = 0; i < CC_BUILTIN_COUNT; ++i) {
		if (strlen(cc_builtins[i].keyword) == word && strncmp(cc_builtins[i].keyword, start, word) == 0) {
			cc_builtins[i].run(r, args);
			return;
		}
	}
	cc_puts(r, "Unrecognized command\n");
}

/* Copy `len` bytes of input into a NUL-terminated line without its ending, then run it. */
static unsigned int cc_run_text(cc_ref r, const char *text, size_t len)
{
	while (len && (text[len - 1] == '\n' || text[len - 1] == '\r'))
		--len;
	char *line = cellConsoleMemalign(1, len + 1);
	if (!line)
		return CC_RESULT(CELL_CONSOLE_ENOMEM);
	memcpy(line, text, len);
	line[len] = '\0';
	cc_enter();
	cc_run_line(r, line);
	cc_leave();
	cellConsoleFree(line);
	return CELL_CONSOLE_OK;
}

static void cc_read_connections(void)
{
	for (unsigned int i = 0; i < CELL_CONSOLE_MAX_CONNECTIONS; ++i) {
		if (!cc.connections[i].used)
			continue;
		cc_ref r = cc_ref_of(i);
		/* Stop reading as soon as the slot no longer holds this connection. */
		for (cc_connection *c; (c = cc_live(r)) != NULL;) {
			CellConsoleReadLine fn = c->read_line;
			void *priv = c->priv;
			char *buf = NULL;
			cc_enter();
			int n = fn(priv, &buf);
			cc_leave();
			if (n <= 0 || !buf || !cc_live(r))
				break;
			if (cc_run_text(r, buf, (size_t)n) != CELL_CONSOLE_OK)
				break;
		}
		cc_flush(r); /* no-op if the connection went away */
	}
}


void cc_remove_hook_set(void (*fn)(void *conn_priv)) { cc_remove_hook = fn; }

void cc_pause_service_set(void (*fn)(void *), void *priv)
{
	cc_pause_service = fn;
	cc_pause_service_priv = priv;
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
		if (cc_pause_service)
			cc_pause_service(cc_pause_service_priv);
		cc_read_connections();
	}
	cc_enter(); /* tasks removed during the walk stay allocated until it ends */
	for (cc_task *t = cc.tasks; t; t = t->next)
		if (!t->dead)
			t->func(t->priv);
	cc_leave();
	return CELL_CONSOLE_OK;
}

unsigned int cellConsoleProcessBatch(unsigned int uiConnection, const char *pcBatch, int iLength)
{
	if (!cc.initialized)
		return CC_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!cc_conn(uiConnection) || !pcBatch || iLength < 0)
		return CC_RESULT(CELL_CONSOLE_EINVAL);
	cc_ref r = cc_ref_of(uiConnection);
	size_t len = (size_t)iLength;
	unsigned int lines = 0;
	size_t pos = 0;
	/* The rest of the batch belongs to this connection only: stop once it is gone. */
	while (pos < len && cc_live(r)) {
		size_t end = pos;
		while (end < len && pcBatch[end] != '\n' && pcBatch[end] != '\0')
			++end;
		const char *line = pcBatch + pos;
		size_t n = end - pos;
		size_t skip = 0;
		while (skip < n && (line[skip] == ' ' || line[skip] == '\t' || line[skip] == '\r'))
			++skip;
		if (skip < n) {
			unsigned int res = cc_run_text(r, line, n);
			if (res != CELL_CONSOLE_OK)
				return res;
			++lines;
		}
		if (end < len && pcBatch[end] == '\0')
			break;
		pos = end + 1;
	}
	return lines;
}
