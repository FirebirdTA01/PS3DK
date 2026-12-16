/*
 * A module with static C++ objects.  Their constructors run before
 * module_start, their destructors after module_stop.
 */
#include <stdlib.h>
#include <sys/prx.h>
#include <sys/moduleexport.h>

#include "static_objects.h"

SYS_MODULE_INFO(static_objects, 0, 1, 0);
SYS_MODULE_START(objects_start);
SYS_MODULE_STOP(objects_stop);

SYS_LIB_DECLARE(objects, SYS_LIB_AUTO_EXPORT);
SYS_LIB_EXPORT(obj_constructed, objects);
SYS_LIB_EXPORT(obj_value, objects);

static event_log *events;
static uint32_t constructed;
static uint32_t constructed_at_start;

static void note(uint32_t what)
{
	if (events && events->events < 15)
		events->event[events->events++] = what;
}

class Object {
public:
	Object(uint32_t v, uint32_t e) : value(v * (constructed + 1)), event(e) { constructed++; }
	~Object() { note(event); }
	uint32_t value;
	uint32_t event;
};

static volatile uint32_t three = 3;     /* keeps the constructors at run time */
static Object first(three, FIRST_DESTROYED);
static Object second(three + 2, SECOND_DESTROYED);

static void at_exit(void)
{
	note(AT_EXIT);
}

extern "C" int objects_start(size_t args, void *argp)
{
	if (args >= sizeof(uint32_t) && argp)
		events = (event_log *)(uintptr_t)*(uint32_t *)argp;
	constructed_at_start = constructed;
	note(MODULE_START);
	return atexit(at_exit) ? SYS_PRX_NO_RESIDENT : SYS_PRX_RESIDENT;
}

extern "C" int objects_stop(size_t args, void *argp)
{
	if (args >= sizeof(uint32_t) && argp && *(uint32_t *)argp == REFUSE_STOP) {
		note(STOP_REFUSED);
		return SYS_PRX_STOP_FAIL;
	}
	note(MODULE_STOP);
	return SYS_PRX_STOP_OK;
}

uint32_t obj_constructed(void)
{
	return constructed_at_start;
}

uint32_t obj_value(void)
{
	return first.value * 100 + second.value;
}
