/* Application configuration for the newlib malloc heap.  The heap grows on
 * demand: it takes memory from the system in pages of the process's malloc
 * page size as malloc needs it, up to the user memory available. */
#ifndef PS3TC_SYS_HEAP_CONFIG_H
#define PS3TC_SYS_HEAP_CONFIG_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
extern const uint64_t __ps3tc_heap_size;
extern const unsigned char __ps3tc_heap_config_anchor;
/* The heap's upper limit in bytes: the PS3TC_HEAP_SIZE request rounded up to
 * whole 1 MiB units, or the address space reserved for the heap when the
 * application sets no limit; 0 before the runtime is ready.  Runtimes older
 * than this query do not define it: declare it weak to detect them. */
uint64_t __ps3tc_heap_capacity(void);
#ifdef __cplusplus
}
#endif

/* Use once at global scope in a C or C++ application translation unit:
 *     PS3TC_HEAP_SIZE(UINT64_C(128) * 1024 * 1024);
 * It sets an upper LIMIT for the heap in bytes, rounded UP to whole 1 MiB;
 * memory is still taken only as the heap grows.  Zero, rounding overflow and
 * sizes outside the address limits are refused at startup with one TTY
 * diagnostic and process exit status 1.
 * Without this macro the heap has no limit of its own and grows until the
 * user memory runs out.
 *
 * An ordinary app object needs no linker option. If this definition lives
 * inside a static library, force its member into the link with
 *     -Wl,-u,__ps3tc_heap_config_anchor
 * Strong symbols in unextracted archive members cannot override the SDK's
 * weak default. Exactly one application definition is permitted.
 * See docs/abi/newlib-heap.md for examples and failure diagnostics.
 */
#define PS3TC_HEAP_SIZE(bytes) \
    const uint64_t __ps3tc_heap_size = (uint64_t)(bytes); \
    const unsigned char __ps3tc_heap_config_anchor = 0
#endif
