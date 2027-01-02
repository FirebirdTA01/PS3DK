/* The loader consumes its marker and forwards the remaining arguments
   to the program through the linker's --wrap=main entry point. */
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
