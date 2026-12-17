/* malloc.h wrapper -- chains to newlib via #include_next.
 *
 * newlib declares malloc_stats() without an argument here; on the PS3 it is
 * int malloc_stats(struct malloc_managed_size *) of <stdlib.h>.  C allows one
 * of the two, so newlib's is hidden.  mallinfo() gives its numbers.
 *
 * The forward runs on every inclusion, outside the include guard; see
 * <stdlib.h>.
 */
#include <stdlib.h>

#define malloc_stats __ps3dk_libc_malloc_stats
#include_next <malloc.h>
#undef malloc_stats
