/*
 * lv2-prx-runtime.c - constructors and destructors of a module (PRX).
 *
 * Linked into a module through lv2-prx-crt-cxx.o.  The management record of
 * that object names the two functions at the end of this file.  For a module
 * with a module_prologue the system does not call module_start: it calls the
 * prologue and passes module_start to it, then the two arguments.  The
 * prologue has to make that call and to return its result.  module_epilogue
 * and module_stop work the same way.  So static objects exist for the whole
 * life of the module: they are destroyed when module_stop agrees to the stop,
 * or when module_start does not want the module to stay.
 *
 * atexit and __cxa_atexit are here because newlib's need its lock and heap,
 * which the program's start code sets up and a module does not have.  The
 * table is fixed; a registration that does not fit returns -1, as C allows.
 */
#include <stddef.h>

typedef void (*function)(void);
typedef int (*entry)(size_t args, void *argp);

/* As in <sys/prx.h>, which is installed later than this file is built. */
enum { SYS_PRX_RESIDENT = 0, SYS_PRX_STOP_OK = 0 };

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

static void destroy(void)
{
    unsigned n;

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
}

int __ps3dk_prx_prologue(entry module_start, size_t args, void *argp)
{
    for (function *f = __preinit_array_start; f < __preinit_array_end; f++)
        (*f)();
    /* The compiler puts the constructors into .ctors; it is run backwards. */
    for (function *f = __prx_ctors_end; f > __prx_ctors_start;)
        (*--f)();
    for (function *f = __init_array_start; f < __init_array_end; f++)
        (*f)();
    int result = module_start(args, argp);
    if (result != SYS_PRX_RESIDENT)
        destroy();              /* the system unloads it without a stop */
    return result;
}

int __ps3dk_prx_epilogue(entry module_stop, size_t args, void *argp)
{
    int result = module_stop(args, argp);

    if (result == SYS_PRX_STOP_OK)
        destroy();              /* else the module goes on */
    return result;
}
