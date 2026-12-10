/* Shared between the console core (console.c) and its plugins (variables.c). */
#ifndef LIBCONTROL_CONSOLE_INTERNAL_H
#define LIBCONTROL_CONSOLE_INTERNAL_H

#include <stddef.h>

/* A connection as seen by code that runs callbacks: slot plus generation.
 * Output through a stale ref is dropped. */
typedef struct cc_ref {
	unsigned int handle;
	unsigned int generation;
} cc_ref;

int cc_initialized(void);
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

#endif
