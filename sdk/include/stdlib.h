/* stdlib.h wrapper -- chains to newlib via #include_next, then adds the
 * memory functions that binary-compatible samples expect in <stdlib.h>.
 * newlib has memalign and malloc_usable_size, but only in <malloc.h>.
 *
 * The forward runs on every inclusion, outside the include guard (as
 * stdarg.h does): every copy of this wrapper on the include path then
 * chains on, and libc's header is always reached.  With the forward inside
 * the guard, a second copy (the SDK's own build sees the source and the
 * installed one) was skipped whole and libc's <stdlib.h> never read.
 */
#include_next <stdlib.h>

#ifndef _PS3DK_STDLIB_WRAPPER_H
#define _PS3DK_STDLIB_WRAPPER_H

/* Defense-in-depth: the forward above must have reached libc's <stdlib.h>.
   Gated on the PS3 PPU target macro so the check runs only under our (GCC)
   toolchain, where _STDLIB_H_ is newlib's guard; excluded under __clang__ because
   clang-based tooling (clangd) cannot model the -isystem #include_next ordering
   and would false-positive. Inert under host/IDE analysis. */
#if defined(__lv2ppu__) && !defined(__clang__) && !defined(_STDLIB_H_)
# error "PS3DK <stdlib.h> wrapper: real <stdlib.h> not reached; check the include path for a libc <stdlib.h>."
#endif

#ifdef __cplusplus
extern "C" {
#endif

void *memalign(size_t, size_t);
size_t malloc_usable_size(void *);

/* How much memory malloc has.  The same struct serves <mspace.h>. */
struct malloc_managed_size {
    size_t max_system_size;     /* the most it ever had from the system */
    size_t current_system_size; /* what it has from the system now */
    size_t current_inuse_size;  /* what the program holds of that */
};

/* The other linker names keep them apart from libc's malloc_stats(void) and
 * from the firmware's reallocalign, which works on another heap. */
int malloc_stats(struct malloc_managed_size *) __asm__("__ps3dk_malloc_stats");
int malloc_stats_fast(struct malloc_managed_size *) __asm__("__ps3dk_malloc_stats_fast");
void *reallocalign(void *, size_t, size_t) __asm__("__ps3dk_reallocalign");

#ifdef __cplusplus
}

/* Every <stdlib.h> function is also a std:: name, so std::memalign and the
 * others work after <cstdlib>. */
namespace std {
using ::memalign;
using ::malloc_usable_size;
using ::malloc_managed_size;
using ::malloc_stats;
using ::malloc_stats_fast;
using ::reallocalign;
}
#endif

#endif /* _PS3DK_STDLIB_WRAPPER_H */
