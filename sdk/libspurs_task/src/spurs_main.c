/* main for a task program linked with the ordinary start code and -lspurs,
 * without -mspurs-task (for example with -Ttext 0x3000): the start code passes
 * the task's two arguments on as main's, and the program's entry is
 * cellSpursMain.  An own archive member, so a program with its own main never
 * gets it. */
#include <stdint.h>
#include <spu_intrinsics.h>

extern void cellSpursMain(qword argTask, uint64_t argTaskset);
extern void cellSpursExit(void) __attribute__((noreturn));

/* C has no main with these parameters, so only the symbol has that name. */
int spurs_main(qword argTask, uint64_t argTaskset) __asm__("main");

int spurs_main(qword argTask, uint64_t argTaskset)
{
	cellSpursMain(argTask, argTaskset);
	cellSpursExit();
}
