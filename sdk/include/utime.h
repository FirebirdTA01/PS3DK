/* newlib's <utime.h> uses time_t without declaring it.  The forward runs on
 * every inclusion, outside an include guard, as in our <time.h>. */
#include <sys/types.h>
#include_next <utime.h>
