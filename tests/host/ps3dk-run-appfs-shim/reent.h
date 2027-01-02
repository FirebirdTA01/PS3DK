/* newlib's reentrancy structure, for the Linux host test of ps3dk_run_appfs.c. */
#pragma once
#include <sys/types.h>
struct _reent { int _errno; };
typedef ssize_t _ssize_t;
typedef off_t _off_t;
typedef off_t _off64_t;
#define socketclose close
int close(int);
