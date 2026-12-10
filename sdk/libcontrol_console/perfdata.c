/* libcontrol_console: performance data sets and the perf_* commands.
 * See <cell/console/plugins/performance_data.h> and docs/sdk/libcontrol_console.md. */
#include <cell/console/plugins/performance_data.h>

#include "console_internal.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CCP_RESULT(code) ((unsigned int)(code))
#define CCP_FIRST_HANDLE 1u

typedef struct ccp_set {
	struct ccp_set *next;
	unsigned int handle;
	char *name;
	CellConsolePerfDataType type;
	unsigned int ncols;
	char **cols;
	unsigned int ngroups;
	char **groups;
	unsigned int *map;   /* group index per column */
	uint64_t *values;    /* being set; doubles stored by their bits */
	uint64_t *published; /* the sample hosts read */
	int dead;
} ccp_set;

static struct {
	ccp_set *sets; /* creation order */
	ccp_set *current;
	unsigned int next_handle;
	int commands_added;
	int has_dead;
} ccp = {NULL, NULL, CCP_FIRST_HANDLE, 0, 0};

static const char *const ccp_type_names[] = {"double", "uint32", "uint64"};

/* ---- memory ---------------------------------------------------------------------- */
static char *ccp_strdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = cellConsoleMemalign(1, n);
	if (d)
		memcpy(d, s, n);
	return d;
}

static void ccp_free_names(char **names, unsigned int n)
{
	if (!names)
		return;
	for (unsigned int i = 0; i < n; ++i)
		cellConsoleFree(names[i]);
	cellConsoleFree(names);
}

static void ccp_free_set(ccp_set *s)
{
	cellConsoleFree(s->name);
	ccp_free_names(s->cols, s->ncols);
	ccp_free_names(s->groups, s->ngroups);
	cellConsoleFree(s->map);
	cellConsoleFree(s->values);
	cellConsoleFree(s->published);
	cellConsoleFree(s);
}

void ccp_sweep(void)
{
	if (!ccp.has_dead)
		return;
	ccp.has_dead = 0;
	for (ccp_set **ps = &ccp.sets; *ps;) {
		ccp_set *s = *ps;
		if (s->dead) {
			*ps = s->next;
			ccp_free_set(s);
		} else {
			ps = &s->next;
		}
	}
}

static ccp_set *ccp_find(unsigned int handle)
{
	for (ccp_set *s = ccp.sets; s; s = s->next)
		if (!s->dead && s->handle == handle)
			return s;
	return NULL;
}

static ccp_set *ccp_current(void)
{
	if (ccp.current && !ccp.current->dead)
		return ccp.current;
	for (ccp_set *s = ccp.sets; s; s = s->next)
		if (!s->dead)
			return ccp.current = s;
	return ccp.current = NULL;
}

/* ---- the perf_* commands ---------------------------------------------------------------- */
/* Write one value with the column type's format, straight to the connection
 * (no scratch buffer: a large double prints in full). */
static void ccp_put_value(cc_ref r, const ccp_set *s, uint64_t raw)
{
	switch (s->type) {
	case CELL_CONSOLE_PERF_TYPE_DOUBLE: {
		double d;
		memcpy(&d, &raw, sizeof d);
		cc_printf(r, ",%f", d);
		break;
	}
	case CELL_CONSOLE_PERF_TYPE_UINT32: cc_printf(r, ",%u", (unsigned)raw); break;
	default: cc_printf(r, ",%llu", (unsigned long long)raw); break;
	}
}

/* perf_data: every name must be a column of the current set, or the reply carries no values. */
static void ccp_perf_data(cc_ref r, ccp_set *s, const char *args)
{
	if (!*args || !s) {
		cc_puts(r, "PERF_DATA\n");
		return;
	}
	unsigned int count = 1;
	for (const char *p = args; *p; ++p)
		count += *p == ',';
	unsigned int *idx = cellConsoleMemalign(sizeof(unsigned int), count * sizeof(unsigned int));
	if (!idx) {
		cc_puts(r, "PERF_DATA,\n");
		return;
	}
	unsigned int n = 0;
	int bad = 0;
	const char *p = args;
	while (*p && !bad) {
		while (*p == ' ' || *p == '\t')
			++p;
		size_t len = strcspn(p, ",");
		size_t trimmed = len;
		while (trimmed && (p[trimmed - 1] == ' ' || p[trimmed - 1] == '\t'))
			--trimmed;
		unsigned int found = s->ncols;
		for (unsigned int i = 0; i < s->ncols; ++i)
			if (strlen(s->cols[i]) == trimmed && strncmp(s->cols[i], p, trimmed) == 0) {
				found = i;
				break;
			}
		if (found == s->ncols)
			bad = 1;
		else
			idx[n++] = found;
		p += len;
		if (*p == ',')
			++p;
	}
	if (bad || n == 0) {
		cc_puts(r, "PERF_DATA,\n");
	} else {
		cc_puts(r, "PERF_DATA");
		for (unsigned int i = 0; i < n; ++i)
			ccp_put_value(r, s, s->published[idx[i]]);
		cc_puts(r, "\n");
	}
	cellConsoleFree(idx);
}

static CellConsoleInputProcessorResult ccp_cmd(unsigned int conn, const char *line, void *priv, int cont)
{
	(void)cont, (void)priv;
	/* One connection reference for the whole reply: if a write callback replaces
	 * the connection, the rest of this reply is dropped, not sent to the newcomer. */
	cc_ref r = cc_ref_now(conn);
	size_t word = strcspn(line, " \t");
	const char *args = line + word;
	while (*args == ' ' || *args == '\t')
		++args;
	ccp_set *s = ccp_current();

	if (word == 18 && strncmp(line, "perf_data_set_list", word) == 0) {
		unsigned int n = 0;
		for (ccp_set *x = ccp.sets; x; x = x->next)
			n += !x->dead;
		cc_printf(r, "PERF_DATA_SETS,%u", n);
		for (ccp_set *x = ccp.sets; x; x = x->next)
			if (!x->dead)
				cc_printf(r, ",%s", x->name);
		cc_puts(r, "\n");
	} else if (word == 13 && strncmp(line, "perf_data_set", word) == 0) {
		ccp_set *found = NULL;
		for (ccp_set *x = ccp.sets; x && *args; x = x->next)
			if (!x->dead && strcmp(x->name, args) == 0) {
				found = x;
				break;
			}
		if (found)
			ccp.current = found;
		cc_puts(r, found ? "PERF_DATA_SET OK\n" : "PERF_DATA_SET BAD\n");
	} else if (word == 9 && strncmp(line, "perf_list", word) == 0) {
		if (!s) {
			cc_puts(r, "PERF_LIST\n");
			return CELL_CONSOLE_INPUT_PROCESSED;
		}
		cc_printf(r, "PERF_LIST,%s,%u", ccp_type_names[s->type], s->ncols);
		for (unsigned int i = 0; i < s->ncols; ++i)
			cc_printf(r, ",%s", s->cols[i]);
		cc_puts(r, "\n");
	} else if (word == 15 && strncmp(line, "perf_group_list", word) == 0) {
		if (!s) {
			cc_puts(r, "PERF_GROUP_LIST\n");
			return CELL_CONSOLE_INPUT_PROCESSED;
		}
		cc_printf(r, "PERF_GROUP_LIST,%u", s->ngroups);
		for (unsigned int i = 0; i < s->ngroups; ++i)
			cc_printf(r, ",%s", s->groups[i]);
		cc_printf(r, "\nPERF_GROUP_MAP,%u", s->ncols);
		for (unsigned int i = 0; i < s->ncols; ++i)
			cc_printf(r, ",%u", s->map[i]);
		cc_puts(r, "\n");
	} else if (word == 9 && strncmp(line, "perf_data", word) == 0) {
		ccp_perf_data(r, s, args);
	} else {
		return CELL_CONSOLE_INPUT_NOT_PROCESSED;
	}
	return CELL_CONSOLE_INPUT_PROCESSED;
}

static const struct {
	const char *keyword, *description, *usage;
} ccp_commands[] = {
	{"perf_data_set", "Choose the current performance data set", "<string name>"},
	{"perf_data_set_list", "List the performance data sets", ""},
	{"perf_data", "Show the current set's published values of the named columns", "<string name>, ..."},
	{"perf_group_list", "Show the current set's groups and each column's group", ""},
	{"perf_list", "Show the current set's value type and column names", ""},
};

/* The perf_* commands appear when the first data set is made. */
static void ccp_add_commands(void)
{
	if (ccp.commands_added)
		return;
	ccp.commands_added = 1;
	for (size_t i = 0; i < sizeof ccp_commands / sizeof ccp_commands[0]; ++i)
		cellConsoleInputProcessorAdd(ccp_commands[i].keyword, ccp_commands[i].description, ccp_commands[i].usage,
		                             &ccp, ccp_cmd);
}

/* ---- data sets ------------------------------------------------------------------------------ */
static char **ccp_names(unsigned int n, const char **list, va_list *ap)
{
	char **names = cellConsoleMemalign(sizeof(char *), n * sizeof(char *));
	if (!names)
		return NULL;
	memset(names, 0, n * sizeof(char *));
	for (unsigned int i = 0; i < n; ++i) {
		const char *s = list ? list[i] : va_arg(*ap, const char *);
		if (!s || !*s || strchr(s, ',') || !(names[i] = ccp_strdup(s))) {
			ccp_free_names(names, n);
			return NULL;
		}
	}
	return names;
}

static unsigned int ccp_create(const char *name, CellConsolePerfDataType type, unsigned int ncols, const char **list,
                               va_list *ap)
{
	if (!cc_initialized())
		return CCP_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!name || !*name || strchr(name, ',') || ncols == 0 || ncols > 4096 || (unsigned)type > CELL_CONSOLE_PERF_TYPE_UINT64)
		return CCP_RESULT(CELL_CONSOLE_EINVAL);
	ccp_set *s = cellConsoleMemalign(8, sizeof *s);
	if (!s)
		return CCP_RESULT(CELL_CONSOLE_ENOMEM);
	memset(s, 0, sizeof *s);
	s->type = type;
	s->ncols = ncols;
	s->name = ccp_strdup(name);
	s->cols = ccp_names(ncols, list, ap);
	s->map = cellConsoleMemalign(sizeof(unsigned int), ncols * sizeof(unsigned int));
	s->values = cellConsoleMemalign(8, ncols * sizeof(uint64_t));
	s->published = cellConsoleMemalign(8, ncols * sizeof(uint64_t));
	if (!s->name || !s->cols || !s->map || !s->values || !s->published) {
		/* bad column names (empty, NULL, containing ',') or no memory */
		unsigned int r = s->name && !s->cols ? CCP_RESULT(CELL_CONSOLE_EINVAL) : CCP_RESULT(CELL_CONSOLE_ENOMEM);
		ccp_free_set(s);
		return r;
	}
	memset(s->map, 0, ncols * sizeof(unsigned int));
	memset(s->values, 0, ncols * sizeof(uint64_t));
	memset(s->published, 0, ncols * sizeof(uint64_t));
	s->handle = ccp.next_handle++;
	ccp_set **tail = &ccp.sets;
	while (*tail)
		tail = &(*tail)->next;
	*tail = s;
	ccp_add_commands();
	return s->handle;
}

unsigned int cellConsolePerfDataSetColumns(const char *pcDataSetName, CellConsolePerfDataType type,
                                           unsigned int uiColumnCount, ...)
{
	va_list ap;
	va_start(ap, uiColumnCount);
	unsigned int r = ccp_create(pcDataSetName, type, uiColumnCount, NULL, &ap);
	va_end(ap);
	return r;
}

unsigned int cellConsolePerfDataSetColumnList(const char *pcDataSetName, CellConsolePerfDataType type,
                                              unsigned int uiColumnCount, const char **ppcNames)
{
	if (!ppcNames)
		return cc_initialized() ? CCP_RESULT(CELL_CONSOLE_EINVAL) : CCP_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	return ccp_create(pcDataSetName, type, uiColumnCount, ppcNames, NULL);
}

/* Look up a live data set for the calls below; *err receives the error code. */
static ccp_set *ccp_get(unsigned int handle, unsigned int *err)
{
	if (!cc_initialized()) {
		*err = CCP_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
		return NULL;
	}
	ccp_set *s = ccp_find(handle);
	*err = s ? CELL_CONSOLE_OK : CCP_RESULT(CELL_CONSOLE_EINVAL);
	return s;
}

static unsigned int ccp_groups(unsigned int handle, unsigned int n, const char **list, va_list *ap)
{
	unsigned int err;
	ccp_set *s = ccp_get(handle, &err);
	if (!s)
		return err;
	if (n == 0 || n > 4096)
		return CCP_RESULT(CELL_CONSOLE_EINVAL);
	char **names = ccp_names(n, list, ap);
	if (!names)
		return CCP_RESULT(CELL_CONSOLE_EINVAL);
	ccp_free_names(s->groups, s->ngroups);
	s->groups = names;
	s->ngroups = n;
	for (unsigned int i = 0; i < s->ncols; ++i)
		if (s->map[i] >= n)
			s->map[i] = 0;
	return CELL_CONSOLE_OK;
}

unsigned int cellConsolePerfDataSetGroups(unsigned int uiDataSet, unsigned int uiGroupCount, ...)
{
	va_list ap;
	va_start(ap, uiGroupCount);
	unsigned int r = ccp_groups(uiDataSet, uiGroupCount, NULL, &ap);
	va_end(ap);
	return r;
}

unsigned int cellConsolePerfDataSetGroupList(unsigned int uiDataSet, unsigned int uiGroupCount, const char **ppcNames)
{
	if (!ppcNames)
		return cc_initialized() ? CCP_RESULT(CELL_CONSOLE_EINVAL) : CCP_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	return ccp_groups(uiDataSet, uiGroupCount, ppcNames, NULL);
}

static unsigned int ccp_map(unsigned int handle, const unsigned int *list, va_list *ap)
{
	unsigned int err;
	ccp_set *s = ccp_get(handle, &err);
	if (!s)
		return err;
	unsigned int *tmp = cellConsoleMemalign(sizeof(unsigned int), s->ncols * sizeof(unsigned int));
	if (!tmp)
		return CCP_RESULT(CELL_CONSOLE_ENOMEM);
	unsigned int r = CELL_CONSOLE_OK;
	for (unsigned int i = 0; i < s->ncols && r == CELL_CONSOLE_OK; ++i) {
		tmp[i] = list ? list[i] : va_arg(*ap, unsigned int);
		if (s->ngroups ? tmp[i] >= s->ngroups : tmp[i] != 0)
			r = CCP_RESULT(CELL_CONSOLE_EINVAL); /* name the groups first */
	}
	if (r == CELL_CONSOLE_OK)
		memcpy(s->map, tmp, s->ncols * sizeof(unsigned int));
	cellConsoleFree(tmp);
	return r;
}

unsigned int cellConsolePerfDataSetGroupMap(unsigned int uiDataSet, ...)
{
	va_list ap;
	va_start(ap, uiDataSet);
	unsigned int r = ccp_map(uiDataSet, NULL, &ap);
	va_end(ap);
	return r;
}

unsigned int cellConsolePerfDataSetGroupMapList(unsigned int uiDataSet, unsigned int *puiGroupMap)
{
	if (!puiGroupMap)
		return cc_initialized() ? CCP_RESULT(CELL_CONSOLE_EINVAL) : CCP_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	return ccp_map(uiDataSet, puiGroupMap, NULL);
}

/* ---- values ----------------------------------------------------------------------------------- */
static uint64_t ccp_arg(const ccp_set *s, va_list *ap)
{
	switch (s->type) {
	case CELL_CONSOLE_PERF_TYPE_DOUBLE: {
		double d = va_arg(*ap, double);
		uint64_t raw;
		memcpy(&raw, &d, sizeof raw);
		return raw;
	}
	case CELL_CONSOLE_PERF_TYPE_UINT32: return va_arg(*ap, unsigned int);
	default: return va_arg(*ap, uint64_t);
	}
}

static uint64_t ccp_element(const ccp_set *s, const void *array, unsigned int i)
{
	if (s->type == CELL_CONSOLE_PERF_TYPE_UINT32)
		return ((const uint32_t *)array)[i];
	uint64_t raw;
	memcpy(&raw, (const char *)array + 8 * i, sizeof raw); /* uint64_t or double */
	return raw;
}

unsigned int cellConsolePerfDataSetValues(unsigned int uiDataSet, ...)
{
	unsigned int err;
	ccp_set *s = ccp_get(uiDataSet, &err);
	if (!s)
		return err;
	va_list ap;
	va_start(ap, uiDataSet);
	for (unsigned int i = 0; i < s->ncols; ++i)
		s->values[i] = ccp_arg(s, &ap);
	va_end(ap);
	return CELL_CONSOLE_OK;
}

unsigned int cellConsolePerfDataSetValueList(unsigned int uiDataSet, void *pvValues)
{
	unsigned int err;
	ccp_set *s = ccp_get(uiDataSet, &err);
	if (!s)
		return err;
	if (!pvValues)
		return CCP_RESULT(CELL_CONSOLE_EINVAL);
	for (unsigned int i = 0; i < s->ncols; ++i)
		s->values[i] = ccp_element(s, pvValues, i);
	return CELL_CONSOLE_OK;
}

unsigned int cellConsolePerfDataSetValueByIndex(unsigned int uiDataSet, unsigned int uiIndex, ...)
{
	unsigned int err;
	ccp_set *s = ccp_get(uiDataSet, &err);
	if (!s)
		return err;
	if (uiIndex >= s->ncols)
		return CCP_RESULT(CELL_CONSOLE_EINVAL);
	va_list ap;
	va_start(ap, uiIndex);
	s->values[uiIndex] = ccp_arg(s, &ap);
	va_end(ap);
	return CELL_CONSOLE_OK;
}

unsigned int cellConsolePerfDataSetValueByName(unsigned int uiDataSet, const char *pcName, ...)
{
	unsigned int err;
	ccp_set *s = ccp_get(uiDataSet, &err);
	if (!s)
		return err;
	for (unsigned int i = 0; pcName && i < s->ncols; ++i) {
		if (strcmp(s->cols[i], pcName) != 0)
			continue;
		va_list ap;
		va_start(ap, pcName);
		s->values[i] = ccp_arg(s, &ap);
		va_end(ap);
		return CELL_CONSOLE_OK;
	}
	return CCP_RESULT(CELL_CONSOLE_EINVAL);
}

unsigned int cellConsolePerfDataIncrementDataCounter(unsigned int uiDataSet)
{
	unsigned int err;
	ccp_set *s = ccp_get(uiDataSet, &err);
	if (!s)
		return err;
	memcpy(s->published, s->values, s->ncols * sizeof(uint64_t));
	return CELL_CONSOLE_OK;
}

unsigned int cellConsolePerfDataFree(unsigned int uiDataSet)
{
	unsigned int err;
	ccp_set *s = ccp_get(uiDataSet, &err);
	if (!s)
		return err;
	if (ccp.current == s)
		ccp.current = NULL;
	if (cc_busy()) {
		s->dead = 1;
		ccp.has_dead = 1;
		return CELL_CONSOLE_OK;
	}
	for (ccp_set **ps = &ccp.sets; *ps; ps = &(*ps)->next)
		if (*ps == s) {
			*ps = s->next;
			break;
		}
	ccp_free_set(s);
	return CELL_CONSOLE_OK;
}
