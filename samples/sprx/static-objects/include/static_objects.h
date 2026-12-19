#ifndef STATIC_OBJECTS_H
#define STATIC_OBJECTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The loader passes this to the module; the module writes into it. */
typedef struct {
	uint32_t events;            /* used entries of event[] */
	uint32_t event[15];
} event_log;

enum {
	MODULE_START = 1,
	MODULE_STOP = 2,
	STOP_REFUSED = 3,
	FIRST_DESTROYED = 10,
	SECOND_DESTROYED = 11,
	AT_EXIT = 12
};

/* As the argument of a stop: the module refuses it. */
enum { REFUSE_STOP = 0x5354 };

uint32_t obj_constructed(void); /* static objects that exist, 2 from the start */
uint32_t obj_value(void);       /* what the constructors left */

#ifdef __cplusplus
}
#endif

#endif
