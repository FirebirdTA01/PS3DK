/* edge/edge_printf.h - EDGE_PRINTF: printf, or spu_printf on the SPU.  A
   program may define it before the first Edge header.  */
#ifndef PS3DK_EDGE_PRINTF_H
#define PS3DK_EDGE_PRINTF_H

#ifndef EDGE_PRINTF
# ifdef __SPU__
#  include <spu_printf.h>
#  define EDGE_PRINTF spu_printf
# else
#  include <stdio.h>
#  define EDGE_PRINTF printf
# endif
#endif

#endif
