/* A second source file, in C++, that adds an export to a library of its own. */
#define SOURCE_EXPORTS_MODULE
#include <sys/moduleexport.h>

#include "source_exports.h"

SYS_LIB_EXPORT(src_count, src_state);

static uint32_t calls;

extern "C" uint32_t src_count(void)
{
	return ++calls;
}
