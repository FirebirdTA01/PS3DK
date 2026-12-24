/* libmstream: state shared by the API layer and the mixer adapters. */
#ifndef MS_API_H
#define MS_API_H
#include "ms_names.h"

#include "ms_core.h"

extern ms_system ms_sys;
extern int ms_sys_live;

void ms_fatal(const char *fn, const char *what, int value) __attribute__((noreturn));
/* Every public call starts with ms_set_error(0), so a good call clears the last error (measured).
 * Not cellMSCoreGetVolume1 and cellMSStreamSetPriorityBankMaxLimit, which leave it as it was. */
void ms_set_error(int err);

#endif
