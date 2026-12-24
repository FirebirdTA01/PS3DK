/*
 * A module whose identity, entry points and exports are all in its sources.
 * prx-gen computes the NIDs; there is no exports.S and no exports.yml.
 */
#define SOURCE_EXPORTS_MODULE
#include <sys/prx.h>
#include <sys/moduleexport.h>

#include "source_exports.h"

SYS_MODULE_INFO(source_exports, 0, 1, 0);
SYS_MODULE_START(source_exports_start);
SYS_MODULE_STOP(source_exports_stop);

SYS_LIB_DECLARE(src_math, SYS_LIB_AUTO_EXPORT);
SYS_LIB_DECLARE(src_state, SYS_LIB_AUTO_EXPORT);

SYS_LIB_EXPORT(src_add, src_math);
SYS_LIB_EXPORT_VAR(src_factor, src_math);
SYS_LIB_EXPORT(src_scale, src_math);

int src_factor = 3;
static int started;

int source_exports_start(size_t args, void *argp)
{
	(void)args;
	(void)argp;
	started = 1;
	return SYS_PRX_RESIDENT;
}

int source_exports_stop(size_t args, void *argp)
{
	(void)args;
	(void)argp;
	started = 0;
	return SYS_PRX_STOP_OK;
}

int src_add(int a, int b)
{
	return started ? a + b : -1;
}

int src_scale(int v)
{
	return v * src_factor;
}
