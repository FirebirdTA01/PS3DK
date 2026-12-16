/*
 * lv2-prx-runtime.c - constructors and destructors of a module (PRX).
 *
 * Linked into a module through lv2-prx-crt-cxx.o.  The management record of
 * that object names the two functions at the end of this file.  The system
 * calls module_prologue before module_start and module_epilogue after
 * module_stop, so static objects exist for the whole life of the module.
 *
 * atexit and __cxa_atexit are here because newlib's need its lock and heap,
 * which the program's start code sets up and a module does not have.  The
 * table is fixed; a registration that does not fit returns -1, as C allows.
 */
#include <stddef.h>

typedef void (*function)(void);

/* Bounds from lv2-prx.ld. */
extern function __preinit_array_start[], __preinit_array_end[];
extern function __init_array_start[], __init_array_end[];
extern function __fini_array_start[], __fini_array_end[];

extern function __prx_ctors_start[], __prx_ctors_end[];
extern function __prx_dtors_start[], __prx_dtors_end[];

/* From crtbegin.o in a program.  That object cannot go into a module: it
 * reaches the exception tables, which are in the code segment, through r2. */
void *__dso_handle __attribute__((visibility("hidden")));

#define EXIT_ENTRIES 128

static struct {
    void (*call)(void *);
    void *argument;
} exit_entry[EXIT_ENTRIES];
static unsigned exit_used;

int __cxa_atexit(void (*call)(void *), void *argument, void *dso)
{
    unsigned n = __atomic_load_n(&exit_used, __ATOMIC_RELAXED);

    (void)dso;
    do {
        if (n == EXIT_ENTRIES)
            return -1;
    } while (!__atomic_compare_exchange_n(&exit_used, &n, n + 1, 0,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    exit_entry[n].argument = argument;
    __atomic_store_n(&exit_entry[n].call, call, __ATOMIC_RELEASE);
    return 0;
}

static void call_plain(void *f)
{
    ((function)f)();
}

int atexit(function f)
{
    return __cxa_atexit(call_plain, (void *)f, NULL);
}

int __ps3dk_prx_prologue(size_t args, void *argp)
{
    (void)args;
    (void)argp;
    for (function *f = __preinit_array_start; f < __preinit_array_end; f++)
        (*f)();
    /* The compiler puts the constructors into .ctors; it is run backwards. */
    for (function *f = __prx_ctors_end; f > __prx_ctors_start;)
        (*--f)();
    for (function *f = __init_array_start; f < __init_array_end; f++)
        (*f)();
    return 0;
}

int __ps3dk_prx_epilogue(size_t args, void *argp)
{
    unsigned n;

    (void)args;
    (void)argp;
    /* Last registered, first called.  A destructor may register more. */
    while ((n = __atomic_load_n(&exit_used, __ATOMIC_ACQUIRE)) != 0) {
        void (*call)(void *) = exit_entry[n - 1].call;
        void *argument = exit_entry[n - 1].argument;

        exit_entry[n - 1].call = NULL;
        __atomic_store_n(&exit_used, n - 1, __ATOMIC_RELEASE);
        if (call)
            call(argument);
    }
    for (function *f = __fini_array_end; f > __fini_array_start;)
        (*--f)();
    for (function *f = __prx_dtors_start; f < __prx_dtors_end; f++)
        (*f)();
    return 0;
}
