/* edge/edge_assert.h - EDGE_ASSERT(condition) and EDGE_ASSERT_MSG(condition,
   (format, ...)).  A failure prints and stops the program; with NDEBUG both
   are empty.  A program may define them before the first Edge header.  */
#ifndef PS3DK_EDGE_ASSERT_H
#define PS3DK_EDGE_ASSERT_H

#include <edge/edge_stdint.h>
#include <edge/edge_printf.h>

#ifdef __SPU__
# include <spu_intrinsics.h>
#else
# include <stdlib.h>
#endif

static inline void _edgeAssertionFailure(const char *file, int line)
{
    EDGE_PRINTF("%s:%d: Edge assertion failed\n", file, line);
#ifdef __SPU__
    spu_hcmpeq(0, 0);
#else
    abort();
#endif
}

#ifdef _MSC_VER                                 /* for tools */
# define _EDGE_UNLIKELY(x) (x)
#else
# define _EDGE_UNLIKELY(x) __builtin_expect(x, 0)
#endif

#ifndef EDGE_ASSERT
# ifdef NDEBUG
#  define EDGE_ASSERT(condition) do { (void)sizeof(!(condition)); } while (0)
# else
#  define EDGE_ASSERT(condition) \
    do { \
        if (_EDGE_UNLIKELY(!(condition))) \
            _edgeAssertionFailure(__FILE__, __LINE__); \
    } while (0)
# endif
#endif

#ifndef EDGE_ASSERT_MSG
# ifdef NDEBUG
#  define EDGE_ASSERT_MSG(condition, format) do { (void)sizeof(!(condition)); } while (0)
# else
#  define EDGE_ASSERT_MSG(condition, format) \
    do { \
        if (_EDGE_UNLIKELY(!(condition))) { \
            EDGE_PRINTF format; \
            _edgeAssertionFailure(__FILE__, __LINE__); \
        } \
    } while (0)
# endif
#endif

#endif
