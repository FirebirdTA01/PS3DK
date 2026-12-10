/* libcontrol_console: the variable tracker ("print", "set", "_dump_variables").
 * See <cell/console/plugins/variable_tracker.h> and docs/sdk/libcontrol_console.md. */
#include <cell/console/plugins/variable_tracker.h>

#include "console_internal.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CCV_RESULT(code) ((unsigned int)(code))
#define CCV_UNCATEGORIZED "(uncategorized)"

typedef struct ccv_group {
	struct ccv_group *next;
	unsigned int id; /* 0 = the uncategorized group (never allocated) */
	char *name;
	char *ns; /* NULL when the group has no namespace */
	int dead;
} ccv_group;

typedef struct ccv_var {
	struct ccv_var *next;
	unsigned int id;
	ccv_group *group;
	char *full_name; /* "ns.name" or "name" */
	char *description;
	CellConsoleVariableTypes type;
	void *address;
	unsigned int capacity; /* strings: buffer size including the NUL */
	CellConsoleVariableValidate validate;
	void *validate_data;
	int dead;
} ccv_var;

static struct {
	ccv_group uncategorized;
	ccv_group *groups; /* creation order, after the uncategorized group */
	ccv_var *vars;     /* creation order */
	unsigned int next_group_id, next_var_id;
	unsigned int group_count, var_count; /* live ones */
	int has_dead;
} ccv = {{NULL, 0, CCV_UNCATEGORIZED, NULL, 0}, NULL, NULL, 1, 1, 0, 0, 0};

static const struct {
	const char *print; /* "(int8)" label and the "Invalid int8 value" word */
	const char *dump;  /* type word in _dump_variables */
} ccv_names[] = {
	{"int8", "int8"},     {"uint8", "uint8"},   {"int16", "int16"}, {"uint16", "uint16"},
	{"int32", "int"},     {"uint32", "uint"},   {"int64", "int64"}, {"uint64", "uint64"},
	{"float", "float"},   {"double", "double"}, {"bool", "bool"},   {"string", "string"},
};

/* ---- helpers ---------------------------------------------------------------------- */
static char *ccv_strdup(const char *s, size_t max)
{
	size_t n = strlen(s);
	if (n > max)
		return NULL;
	char *d = cellConsoleMemalign(1, n + 1);
	if (d)
		memcpy(d, s, n + 1);
	return d;
}

static void ccv_free_var(ccv_var *v)
{
	cellConsoleFree(v->full_name);
	cellConsoleFree(v->description);
	cellConsoleFree(v);
}

static void ccv_free_group(ccv_group *g)
{
	cellConsoleFree(g->name);
	cellConsoleFree(g->ns);
	cellConsoleFree(g);
}

void ccv_sweep(void)
{
	if (!ccv.has_dead)
		return;
	ccv.has_dead = 0;
	for (ccv_var **pv = &ccv.vars; *pv;) {
		ccv_var *v = *pv;
		if (v->dead) {
			*pv = v->next;
			ccv_free_var(v);
		} else {
			pv = &v->next;
		}
	}
	for (ccv_group **pg = &ccv.groups; *pg;) {
		ccv_group *g = *pg;
		if (g->dead) {
			*pg = g->next;
			ccv_free_group(g);
		} else {
			pg = &g->next;
		}
	}
}

static ccv_group *ccv_find_group(unsigned int id)
{
	if (id == 0)
		return &ccv.uncategorized;
	for (ccv_group *g = ccv.groups; g; g = g->next)
		if (!g->dead && g->id == id)
			return g;
	return NULL;
}

static ccv_var *ccv_find_var(const char *full_name, size_t len)
{
	for (ccv_var *v = ccv.vars; v; v = v->next)
		if (!v->dead && strlen(v->full_name) == len && strncmp(v->full_name, full_name, len) == 0)
			return v;
	return NULL;
}

/* ---- groups ------------------------------------------------------------------------ */
static unsigned int ccv_add_group(const char *name, const char *ns)
{
	if (!cc_initialized())
		return CCV_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	if (!name || !*name)
		return CCV_RESULT(CELL_CONSOLE_EINVAL);
	if (ccv.group_count >= CELL_CONSOLE_MAX_GROUPS - 1) /* the uncategorized group counts too */
		return CCV_RESULT(CELL_CONSOLE_ENOMEM);
	ccv_group *g = cellConsoleMemalign(8, sizeof *g);
	if (!g)
		return CCV_RESULT(CELL_CONSOLE_ENOMEM);
	memset(g, 0, sizeof *g);
	g->name = ccv_strdup(name, CELL_CONSOLE_MAX_VARIABLE_GROUP_NAME_LENGTH);
	if (ns && *ns)
		g->ns = ccv_strdup(ns, CELL_CONSOLE_MAX_VARIABLE_NAMESPACE_LENGTH);
	if (!g->name || (ns && *ns && !g->ns)) {
		unsigned int r = strlen(name) > CELL_CONSOLE_MAX_VARIABLE_GROUP_NAME_LENGTH ||
		                         (ns && strlen(ns) > CELL_CONSOLE_MAX_VARIABLE_NAMESPACE_LENGTH)
		                     ? CCV_RESULT(CELL_CONSOLE_EINVAL)
		                     : CCV_RESULT(CELL_CONSOLE_ENOMEM);
		ccv_free_group(g);
		return r;
	}
	g->id = ccv.next_group_id++;
	ccv_group **tail = &ccv.groups;
	while (*tail)
		tail = &(*tail)->next;
	*tail = g;
	++ccv.group_count;
	return g->id;
}

unsigned int cellConsoleVariableAddGroup(const char *pcGroupName) { return ccv_add_group(pcGroupName, NULL); }

unsigned int cellConsoleVariableAddGroupWithNamespace(const char *pcGroupName, const char *pcNamespace)
{
	return ccv_add_group(pcGroupName, pcNamespace);
}

unsigned int cellConsoleVariableRemoveGroup(unsigned int uiGroup)
{
	if (!cc_initialized())
		return CCV_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	ccv_group *g = uiGroup ? ccv_find_group(uiGroup) : NULL;
	if (!g)
		return CCV_RESULT(CELL_CONSOLE_EINVAL);
	for (ccv_var *v = ccv.vars; v; v = v->next)
		if (!v->dead && v->group == g)
			return CCV_RESULT(CELL_CONSOLE_EINVAL); /* remove its variables first */
	--ccv.group_count;
	if (cc_busy()) {
		g->dead = 1;
		ccv.has_dead = 1;
		return CELL_CONSOLE_OK;
	}
	for (ccv_group **pg = &ccv.groups; *pg; pg = &(*pg)->next)
		if (*pg == g) {
			*pg = g->next;
			break;
		}
	ccv_free_group(g);
	return CELL_CONSOLE_OK;
}

/* ---- variables ------------------------------------------------------------------------ */
static unsigned int ccv_add(unsigned int group_id, const char *name, const char *description, void *address,
                            CellConsoleVariableTypes type, unsigned int capacity, CellConsoleVariableValidate validate,
                            void *validate_data)
{
	if (!cc_initialized())
		return CCV_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	ccv_group *g = ccv_find_group(group_id);
	if (!g || !name || !*name || strchr(name, ' ') || !address ||
	    strlen(name) > CELL_CONSOLE_MAX_VARIABLE_NAME_LENGTH ||
	    (description && strlen(description) > CELL_CONSOLE_MAX_VARIABLE_DESCRIPTION_LENGTH) ||
	    (type == CELL_CONSOLE_VARIABLE_STRING && capacity == 0))
		return CCV_RESULT(CELL_CONSOLE_EINVAL);
	if (ccv.var_count >= CELL_CONSOLE_MAX_VARIABLES)
		return CCV_RESULT(CELL_CONSOLE_ENOMEM);
	ccv_var *v = cellConsoleMemalign(8, sizeof *v);
	if (!v)
		return CCV_RESULT(CELL_CONSOLE_ENOMEM);
	memset(v, 0, sizeof *v);
	size_t ns_len = g->ns ? strlen(g->ns) + 1 : 0;
	v->full_name = cellConsoleMemalign(1, ns_len + strlen(name) + 1);
	v->description = ccv_strdup(description ? description : "", CELL_CONSOLE_MAX_VARIABLE_DESCRIPTION_LENGTH);
	if (!v->full_name || !v->description) {
		ccv_free_var(v);
		return CCV_RESULT(CELL_CONSOLE_ENOMEM);
	}
	if (g->ns) {
		memcpy(v->full_name, g->ns, ns_len - 1);
		v->full_name[ns_len - 1] = '.';
	}
	strcpy(v->full_name + ns_len, name);
	v->id = ccv.next_var_id++;
	v->group = g;
	v->type = type;
	v->address = address;
	v->capacity = capacity;
	v->validate = validate;
	v->validate_data = validate_data;
	ccv_var **tail = &ccv.vars;
	while (*tail)
		tail = &(*tail)->next;
	*tail = v;
	++ccv.var_count;
	return v->id;
}

#define CCV_ADDERS(Name, ctype, TYPE)                                                                                  \
	unsigned int cellConsoleVariableAdd##Name(unsigned int uiGroup, const char *pcName, const char *pcDescription,    \
	                                          ctype *pVariable)                                                       \
	{                                                                                                                  \
		return ccv_add(uiGroup, pcName, pcDescription, pVariable, CELL_CONSOLE_VARIABLE_##TYPE, 0, NULL, NULL);        \
	}                                                                                                                  \
	unsigned int cellConsoleVariableAddValidated##Name(unsigned int uiGroup, const char *pcName,                       \
	                                                   const char *pcDescription, ctype *pVariable,                   \
	                                                   CellConsoleVariableValidate validate, void *pvPrivateData)      \
	{                                                                                                                  \
		return ccv_add(uiGroup, pcName, pcDescription, pVariable, CELL_CONSOLE_VARIABLE_##TYPE, 0, validate,           \
		               pvPrivateData);                                                                                 \
	}

CCV_ADDERS(Int8, int8_t, INT8)
CCV_ADDERS(UInt8, uint8_t, UINT8)
CCV_ADDERS(Int16, int16_t, INT16)
CCV_ADDERS(UInt16, uint16_t, UINT16)
CCV_ADDERS(Int32, int32_t, INT32)
CCV_ADDERS(UInt32, uint32_t, UINT32)
CCV_ADDERS(Int64, int64_t, INT64)
CCV_ADDERS(UInt64, uint64_t, UINT64)
CCV_ADDERS(Float, float, FLOAT)
CCV_ADDERS(Double, double, DOUBLE)
CCV_ADDERS(Bool, CellConsoleBoolean, BOOL)

unsigned int cellConsoleVariableAddString(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                          char *pcVariable, unsigned int uiCapacity)
{
	return ccv_add(uiGroup, pcName, pcDescription, pcVariable, CELL_CONSOLE_VARIABLE_STRING, uiCapacity, NULL, NULL);
}

unsigned int cellConsoleVariableAddValidatedString(unsigned int uiGroup, const char *pcName, const char *pcDescription,
                                                   char *pcVariable, unsigned int uiCapacity,
                                                   CellConsoleVariableValidate validate, void *pvPrivateData)
{
	return ccv_add(uiGroup, pcName, pcDescription, pcVariable, CELL_CONSOLE_VARIABLE_STRING, uiCapacity, validate,
	               pvPrivateData);
}

/* Returns the number of variables still tracked. */
unsigned int cellConsoleVariableRemove(void *pvVariable)
{
	if (!cc_initialized())
		return CCV_RESULT(CELL_CONSOLE_NOT_INITIALIZED);
	for (ccv_var **pv = &ccv.vars; *pv; pv = &(*pv)->next) {
		ccv_var *v = *pv;
		if (v->dead || v->address != pvVariable)
			continue;
		--ccv.var_count;
		if (cc_busy()) {
			v->dead = 1;
			ccv.has_dead = 1;
		} else {
			*pv = v->next;
			ccv_free_var(v);
		}
		return ccv.var_count;
	}
	return CCV_RESULT(CELL_CONSOLE_EINVAL);
}

/* ---- the numeric validator ----------------------------------------------------------------- */
/* value is a whole multiple of m (m != 0), exactly and without libm (the library
 * must not make every console application link -lm).  The remainder is found by
 * subtracting the largest power-of-two multiple of m that fits, which is exact
 * in binary floating point (the operands are within a factor of two). */
static int ccv_is_multiple(double value, double m)
{
	double x = value < 0 ? -value : value;
	double y = m < 0 ? -m : m;
	if (x != x || y != y || x - x != 0)
		return 0; /* NaN, or an infinite value */
	if (y - y != 0)
		return x == 0; /* an infinite multiple */
	while (x >= y) {
		double s = y;
		while (s * 2 <= x) /* doubling is exact, also for subnormals; overflow ends the loop */
			s *= 2;
		x -= s;
	}
	return x == 0;
}

int cellConsoleVariableValidateNumeric(CellConsoleVariableTypes type, CellConsoleVariableValueUnion value,
                                       void *pvVariableAddress, void *pvPrivateData)
{
	(void)pvVariableAddress;
	const CellConsoleVariableValidateNumericParam *p = pvPrivateData;
	if (!p)
		return 0;
/* Every value is a multiple of -1, and MIN % -1 overflows, so -1 is answered without dividing. */
#define CCV_SIGNED_CHECK(member)                                                                                       \
	return value.member >= p->m_min.member && value.member <= p->m_max.member &&                                       \
	       (p->m_multiple.member == 0 || p->m_multiple.member == -1 || value.member % p->m_multiple.member == 0)
#define CCV_UNSIGNED_CHECK(member)                                                                                     \
	return value.member >= p->m_min.member && value.member <= p->m_max.member &&                                       \
	       (p->m_multiple.member == 0 || value.member % p->m_multiple.member == 0)
	switch (type) {
	case CELL_CONSOLE_VARIABLE_INT8: CCV_SIGNED_CHECK(i8);
	case CELL_CONSOLE_VARIABLE_UINT8: CCV_UNSIGNED_CHECK(ui8);
	case CELL_CONSOLE_VARIABLE_BOOL: CCV_UNSIGNED_CHECK(b);
	case CELL_CONSOLE_VARIABLE_INT16: CCV_SIGNED_CHECK(i16);
	case CELL_CONSOLE_VARIABLE_UINT16: CCV_UNSIGNED_CHECK(ui16);
	case CELL_CONSOLE_VARIABLE_INT32: CCV_SIGNED_CHECK(i32);
	case CELL_CONSOLE_VARIABLE_UINT32: CCV_UNSIGNED_CHECK(ui32);
	case CELL_CONSOLE_VARIABLE_INT64: CCV_SIGNED_CHECK(i64);
	case CELL_CONSOLE_VARIABLE_UINT64: CCV_UNSIGNED_CHECK(ui64);
	case CELL_CONSOLE_VARIABLE_FLOAT:
		return value.f >= p->m_min.f && value.f <= p->m_max.f &&
		       (p->m_multiple.f == 0.0f || ccv_is_multiple(value.f, p->m_multiple.f));
	case CELL_CONSOLE_VARIABLE_DOUBLE:
		return value.d >= p->m_min.d && value.d <= p->m_max.d &&
		       (p->m_multiple.d == 0.0 || ccv_is_multiple(value.d, p->m_multiple.d));
	default: return 0;
	}
#undef CCV_SIGNED_CHECK
#undef CCV_UNSIGNED_CHECK
}

/* ---- print and _dump_variables -------------------------------------------------------------- */
/* Format the value of v into buf (print style when `hex` is set, dump style otherwise). */
static void ccv_format(const ccv_var *v, char *buf, size_t size, int print_style)
{
	const void *a = v->address;
	switch (v->type) {
	case CELL_CONSOLE_VARIABLE_INT8:
		snprintf(buf, size, print_style ? "%d (0x%02x)" : "%d", *(const int8_t *)a, (unsigned)*(const uint8_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_UINT8:
		snprintf(buf, size, print_style ? "%u (0x%02x)" : "%u", (unsigned)*(const uint8_t *)a, (unsigned)*(const uint8_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_INT16:
		snprintf(buf, size, print_style ? "%d (0x%04x)" : "%d", *(const int16_t *)a, (unsigned)*(const uint16_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_UINT16:
		snprintf(buf, size, print_style ? "%u (0x%04x)" : "%u", (unsigned)*(const uint16_t *)a,
		         (unsigned)*(const uint16_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_INT32:
		snprintf(buf, size, print_style ? "%" PRId32 " (0x%08" PRIx32 ")" : "%" PRId32, *(const int32_t *)a,
		         *(const uint32_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_UINT32:
		snprintf(buf, size, print_style ? "%" PRIu32 " (0x%08" PRIx32 ")" : "%" PRIu32, *(const uint32_t *)a,
		         *(const uint32_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_INT64:
		snprintf(buf, size, print_style ? "%" PRId64 " (0x%016" PRIx64 ")" : "%" PRId64, *(const int64_t *)a,
		         *(const uint64_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_UINT64:
		snprintf(buf, size, print_style ? "%" PRIu64 " (0x%016" PRIx64 ")" : "%" PRIu64, *(const uint64_t *)a,
		         *(const uint64_t *)a);
		break;
	case CELL_CONSOLE_VARIABLE_FLOAT: snprintf(buf, size, "%f", (double)*(const float *)a); break;
	case CELL_CONSOLE_VARIABLE_DOUBLE: snprintf(buf, size, "%f", *(const double *)a); break;
	case CELL_CONSOLE_VARIABLE_BOOL: snprintf(buf, size, "%s", *(const CellConsoleBoolean *)a ? "true" : "false"); break;
	case CELL_CONSOLE_VARIABLE_STRING: break; /* written directly by print and dump */
	}
}

/* Length of a string variable's text, never past its buffer. */
static size_t ccv_strlen(const ccv_var *v)
{
	const char *s = v->address;
	size_t n = 0;
	while (n < v->capacity && s[n])
		++n;
	return n;
}

static int ccv_print_matches(const ccv_var *v, const char *filter)
{
	return !filter || !*filter || strcmp(v->full_name, filter) == 0 || strcmp(v->group->name, filter) == 0;
}

static void ccv_print_group(cc_ref r, const ccv_group *g, const char *filter)
{
	char value[160];
	cc_printf(r, "GROUP %s\n--------------------\n", g->name);
	for (ccv_var *v = ccv.vars; v; v = v->next) {
		if (v->dead || v->group != g || !ccv_print_matches(v, filter))
			continue;
		if (v->type == CELL_CONSOLE_VARIABLE_STRING) {
			size_t n = ccv_strlen(v);
			cc_printf(r, "(string) %s: len=%u.%u '%.*s'\n", v->full_name, (unsigned)n, v->capacity, (int)n,
			          (const char *)v->address);
			continue;
		}
		ccv_format(v, value, sizeof value, 1);
		cc_printf(r, "(%s) %s: %s\n", ccv_names[v->type].print, v->full_name, value);
	}
	cc_puts(r, "\n");
}

void ccv_cmd_print(cc_ref r, const char *args)
{
	ccv_print_group(r, &ccv.uncategorized, args);
	for (ccv_group *g = ccv.groups; g; g = g->next)
		if (!g->dead)
			ccv_print_group(r, g, args);
}

void ccv_cmd_dump(cc_ref r, const char *args)
{
	char value[160], f, rec;
	cc_delimiters(args, &f, &rec);
	cc_puts(r, "<VARIABLE_DUMP_START>\n");
	for (ccv_var *v = ccv.vars; v; v = v->next) {
		if (v->dead)
			continue;
		if (v->type == CELL_CONSOLE_VARIABLE_STRING) {
			cc_printf(r, "%s%c%s%c%cstring%c%c%.*s%c", v->group->name, f, v->full_name, f, f, f, f,
			          (int)ccv_strlen(v), (const char *)v->address, rec);
			continue;
		}
		ccv_format(v, value, sizeof value, 0);
		cc_printf(r, "%s%c%s%c%c%s%c%c%s%c", v->group->name, f, v->full_name, f, f, ccv_names[v->type].dump, f, f,
		          value, rec);
	}
	if (rec != '\n')
		cc_puts(r, "\n");
	cc_puts(r, "<VARIABLE_DUMP_END>\n");
}

/* ---- set ------------------------------------------------------------------------------------- */
static int ccv_isdigit(char c) { return c >= '0' && c <= '9'; }

/* A number starts with a digit (or ".digit" for floating types), after a sign when one is allowed. */
static int ccv_number_start(const char *s, int sign_allowed, int point_allowed)
{
	if (sign_allowed && (*s == '-' || *s == '+'))
		++s;
	return ccv_isdigit(*s) || (point_allowed && *s == '.' && ccv_isdigit(s[1]));
}

/* Parse a whole-string integer: optional sign, decimal or 0x hexadecimal. */
static int ccv_parse_signed(const char *s, long long lo, long long hi, long long *out)
{
	char *end;
	if (!ccv_number_start(s, 1, 0))
		return 0;
	errno = 0;
	int hex = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ||
	          ((s[0] == '-' || s[0] == '+') && s[1] == '0' && (s[2] == 'x' || s[2] == 'X'));
	long long v = strtoll(s, &end, hex ? 16 : 10);
	if (end == s || *end || errno == ERANGE || v < lo || v > hi)
		return 0;
	*out = v;
	return 1;
}

static int ccv_parse_unsigned(const char *s, unsigned long long hi, unsigned long long *out)
{
	char *end;
	if (!ccv_number_start(s, 0, 0))
		return 0;
	errno = 0;
	int hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
	unsigned long long v = strtoull(s, &end, hex ? 16 : 10);
	if (end == s || *end || errno == ERANGE || v > hi)
		return 0;
	*out = v;
	return 1;
}

static int ccv_parse(const ccv_var *v, const char *text, CellConsoleVariableValueUnion *u)
{
	long long s;
	unsigned long long w;
	char *end;
	memset(u, 0, sizeof *u);
	switch (v->type) {
	case CELL_CONSOLE_VARIABLE_INT8: return ccv_parse_signed(text, INT8_MIN, INT8_MAX, &s) && ((u->i8 = (int8_t)s), 1);
	case CELL_CONSOLE_VARIABLE_UINT8: return ccv_parse_unsigned(text, UINT8_MAX, &w) && ((u->ui8 = (uint8_t)w), 1);
	case CELL_CONSOLE_VARIABLE_INT16: return ccv_parse_signed(text, INT16_MIN, INT16_MAX, &s) && ((u->i16 = (int16_t)s), 1);
	case CELL_CONSOLE_VARIABLE_UINT16: return ccv_parse_unsigned(text, UINT16_MAX, &w) && ((u->ui16 = (uint16_t)w), 1);
	case CELL_CONSOLE_VARIABLE_INT32: return ccv_parse_signed(text, INT32_MIN, INT32_MAX, &s) && ((u->i32 = (int32_t)s), 1);
	case CELL_CONSOLE_VARIABLE_UINT32: return ccv_parse_unsigned(text, UINT32_MAX, &w) && ((u->ui32 = (uint32_t)w), 1);
	case CELL_CONSOLE_VARIABLE_INT64: return ccv_parse_signed(text, INT64_MIN, INT64_MAX, &s) && ((u->i64 = s), 1);
	case CELL_CONSOLE_VARIABLE_UINT64: return ccv_parse_unsigned(text, UINT64_MAX, &w) && ((u->ui64 = w), 1);
	case CELL_CONSOLE_VARIABLE_FLOAT:
		if (!ccv_number_start(text, 1, 1))
			return 0;
		errno = 0;
		u->f = strtof(text, &end);
		return end != text && !*end && errno != ERANGE;
	case CELL_CONSOLE_VARIABLE_DOUBLE:
		if (!ccv_number_start(text, 1, 1))
			return 0;
		errno = 0;
		u->d = strtod(text, &end);
		return end != text && !*end && errno != ERANGE;
	case CELL_CONSOLE_VARIABLE_BOOL:
		if (strcasecmp(text, "true") == 0 || strcmp(text, "1") == 0)
			return (u->b = 1), 1;
		if (strcasecmp(text, "false") == 0 || strcmp(text, "0") == 0)
			return (u->b = 0), 1;
		return 0;
	case CELL_CONSOLE_VARIABLE_STRING: u->pc = (char *)text; return 1;
	}
	return 0;
}

static void ccv_store(ccv_var *v, const CellConsoleVariableValueUnion *u)
{
	switch (v->type) {
	case CELL_CONSOLE_VARIABLE_INT8: *(int8_t *)v->address = u->i8; break;
	case CELL_CONSOLE_VARIABLE_UINT8: *(uint8_t *)v->address = u->ui8; break;
	case CELL_CONSOLE_VARIABLE_INT16: *(int16_t *)v->address = u->i16; break;
	case CELL_CONSOLE_VARIABLE_UINT16: *(uint16_t *)v->address = u->ui16; break;
	case CELL_CONSOLE_VARIABLE_INT32: *(int32_t *)v->address = u->i32; break;
	case CELL_CONSOLE_VARIABLE_UINT32: *(uint32_t *)v->address = u->ui32; break;
	case CELL_CONSOLE_VARIABLE_INT64: *(int64_t *)v->address = u->i64; break;
	case CELL_CONSOLE_VARIABLE_UINT64: *(uint64_t *)v->address = u->ui64; break;
	case CELL_CONSOLE_VARIABLE_FLOAT: *(float *)v->address = u->f; break;
	case CELL_CONSOLE_VARIABLE_DOUBLE: *(double *)v->address = u->d; break;
	case CELL_CONSOLE_VARIABLE_BOOL: *(CellConsoleBoolean *)v->address = u->b; break;
	case CELL_CONSOLE_VARIABLE_STRING: strcpy((char *)v->address, u->pc); break;
	}
}

void ccv_cmd_set(cc_ref r, const char *args)
{
	size_t name_len = strcspn(args, " \t");
	const char *value = args + name_len;
	while (*value == ' ' || *value == '\t')
		++value;
	if (name_len == 0 || !*value) {
		cc_puts(r, "Usage: set <var> value\n");
		return;
	}
	ccv_var *v = ccv_find_var(args, name_len);
	if (!v) {
		cc_printf(r, "Unknown variable '%.*s'\n", (int)name_len, args);
		return;
	}
	/* Strings take the rest of the line; other types take one word. */
	size_t value_len = strlen(value);
	while (value_len && (value[value_len - 1] == ' ' || value[value_len - 1] == '\t'))
		--value_len;
	if (v->type == CELL_CONSOLE_VARIABLE_STRING && value_len >= v->capacity) {
		cc_printf(r, "String value too large for capacity %u\n", v->capacity);
		return;
	}
	char *text = cellConsoleMemalign(1, value_len + 1);
	if (!text)
		return;
	memcpy(text, value, value_len);
	text[value_len] = '\0';
	CellConsoleVariableValueUnion u;
	if (!ccv_parse(v, text, &u))
		cc_printf(r, "Invalid %s value\n", ccv_names[v->type].print);
	else if (v->validate && !v->validate(v->type, u, v->address, v->validate_data))
		cc_printf(r, "Illegal %s value\n", ccv_names[v->type].print);
	else if (!v->dead) /* the validator may have removed it */
		ccv_store(v, &u);
	cellConsoleFree(text);
}
