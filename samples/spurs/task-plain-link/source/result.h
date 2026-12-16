/* Shared by the PPU program and the SPU task. */
#ifndef TASK_PLAIN_LINK_RESULT_H
#define TASK_PLAIN_LINK_RESULT_H

#include <stdint.h>

struct task_result {
	uint32_t done;        /* DONE_VALUE as the last store */
	uint32_t number;      /* the third word of the task argument, doubled */
	uint32_t constructed; /* CTOR_VALUE when the static constructor ran */
	uint32_t dirty;       /* bytes of .bss that were not zero */
	uint32_t lowest;      /* address of the first byte of the program */
	uint32_t pad0;
	uint64_t taskset_arg; /* the second argument of cellSpursMain */
	uint32_t pad[24];
} __attribute__((aligned(128)));

#define DONE_VALUE 0x600dda7au
#define CTOR_VALUE 0x5eedu
#define TASKSET_ARG 0x0123456789abcdefull  /* given to Taskset::create */

#endif
