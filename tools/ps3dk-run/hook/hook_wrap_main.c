/* hook_wrap_main.c - start the ps3dk-run hook in a program linked with
 * -Wl,--wrap=main, so a build that cannot rename the program's main
 * (a Makefile build, see build-make-hook.sh) still gets the hook.
 *
 * With --wrap=main the startup code's call to main reaches __wrap_main; the
 * program's own main is __real_main.  main is never name-mangled, so this
 * one C file serves C and C++ programs alike.  The hook stays inert without
 * the loader's marker in argv, so the same SELF still boots in RPCS3. */
#include <stdio.h>
#include "ps3dk_run_hook.h"

int __real_main(int argc, char **argv);

int __wrap_main(int argc, char **argv)
{
	const char **args = (const char **)argv;
	int hooked = ps3dk_run_hook_start(&argc, &args);
	printf("PS3DK_RUN_HOOK hook=%d\n", hooked);
	fflush(stdout);
	return __real_main(argc, (char **)args);
}
