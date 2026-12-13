/* Shared between the console core (console.c) and its plugins (variables.c). */
#ifndef LIBCONTROL_CONSOLE_INTERNAL_H
#define LIBCONTROL_CONSOLE_INTERNAL_H

#include <stddef.h>

/* These are shared between the library's objects, so they are global symbols
 * of the archive: keep them in the implementation's reserved name space, where
 * they cannot collide with an application's own functions. */
#define cc_initialized __ps3dk_ccon_initialized
#define cc_write __ps3dk_ccon_write
#define cc_puts __ps3dk_ccon_puts
#define cc_printf __ps3dk_ccon_printf
#define cc_enter __ps3dk_ccon_enter
#define cc_leave __ps3dk_ccon_leave
#define cc_busy __ps3dk_ccon_busy
#define ccv_cmd_dump __ps3dk_ccon_var_dump
#define ccv_cmd_set __ps3dk_ccon_var_set
#define ccv_cmd_print __ps3dk_ccon_var_print
#define ccv_sweep __ps3dk_ccon_var_sweep
#define ccp_sweep __ps3dk_ccon_perf_sweep
#define cc_delimiters __ps3dk_ccon_delimiters
#define cc_ref_now __ps3dk_ccon_ref_now
#define cc_pause_service_set __ps3dk_ccon_pause_service_set
#define cc_remove_hook_set __ps3dk_ccon_remove_hook_set

/* A connection as seen by code that runs callbacks: slot plus generation.
 * Output through a stale ref is dropped. */
typedef struct cc_ref {
	unsigned int handle;
	unsigned int generation;
} cc_ref;

int cc_initialized(void);
/* One plugin hook run on every pass of a paused cellConsolePoll, before the
 * connections are read (the network server accepts new clients there). */
void cc_pause_service_set(void (*fn)(void *), void *priv);
/* One plugin hook told the private data of every connection that
 * cellConsoleConnectionRemove takes away, after the slot is cleared (the network
 * server closes that client's socket there). */
void cc_remove_hook_set(void (*fn)(void *conn_priv));
/* The connection now in `handle`, captured once so later output cannot reach a replacement. */
cc_ref cc_ref_now(unsigned int handle);
void cc_write(cc_ref r, const char *s, size_t n);
void cc_puts(cc_ref r, const char *s);
void cc_printf(cc_ref r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Callback sections: entries removed while a section is active must stay
 * allocated (marked dead) until the outermost section ends, when the core
 * calls every plugin's sweep. */
void cc_enter(void);
void cc_leave(void);
int cc_busy(void);

/* ---- the variable tracker (variables.c) ---- */
void ccv_cmd_dump(cc_ref r, const char *args);
void ccv_cmd_set(cc_ref r, const char *args);
void ccv_cmd_print(cc_ref r, const char *args);
void ccv_sweep(void);

/* ---- the performance-data plugin (perfdata.c) ---- */
void ccp_sweep(void);

/* The optional "<field> <record>" arguments of the _dump_ commands: one character
 * each (default TAB and newline). */
void cc_delimiters(const char *args, char *field, char *record);

#endif
