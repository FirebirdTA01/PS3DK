/*! \file commands.h
 \brief RSX commands.

The checked PPU commands reserve space one packet at a time. When the
buffer is short and the callback is missing, refuses the request or supplies
too little space, the void emitter returns without writing that packet or
advancing current. Any buffer change made by the callback remains in
effect. Earlier packets in a multi-packet command can already be present.

A refused rsxFinish or rsxResetCommandBuffer returns without publishing or
waiting. After a refused Finish the GPU is not known to be idle. Callers of
Unsafe commands must provide enough space themselves.
*/

#ifndef __RSX_COMMANDS_H__
#define __RSX_COMMANDS_H__

#include <rsx/gcm_sys.h>
#include <rsx/rsx_program.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_INTERNAL	0

#define RSX_UNSAFE	1
#define RSX_FUNCTION_MACROS
#include <rsx/rsx_function_macros.h>
#include <rsx/commands_inc.h>
#undef RSX_FUNCTION_MACROS
#include <rsx/rsx_function_macros.h>
#undef RSX_UNSAFE

#define RSX_UNSAFE	0
#define RSX_FUNCTION_MACROS
#include <rsx/rsx_function_macros.h>
#include <rsx/commands_inc.h>
#undef RSX_FUNCTION_MACROS
#include <rsx/rsx_function_macros.h>
#undef RSX_UNSAFE

#undef RSX_INTERNAL

#ifdef __cplusplus
	}
#endif

#endif
