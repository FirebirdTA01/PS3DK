/* Entry point that run-hook-inject.cmake adds to a sample: starts the
   ps3dk-run hook, then runs the sample's own main with the arguments the
   hook leaves: the process's argv with the hook's --ps3dk-run= marker
   removed.  Built as C or C++ to match the sample, so the name links either
   way.  The hook reports the sample's exit status.

   The linker's --wrap=main gives this file the entry point; the sample's
   object defines main. */
#include <stdio.h>

#include "ps3dk_run_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

int __real_main(int, char **);

/* libps3dkprof looks for this name to see that the hook is there. */
int ps3dk_sample_main(int argc, char **argv)
{
    return __real_main(argc, argv);
}

int __wrap_main(int argc, char **argv)
{
    int hooked = ps3dk_run_hook_start(&argc, (const char ***)&argv);
    printf("PSGL_SAMPLE_BOOT hook=%d\n", hooked);
    fflush(stdout);
    return __real_main(argc, argv);
}

#ifdef __cplusplus
}
#endif
