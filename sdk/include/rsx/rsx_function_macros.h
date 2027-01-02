#ifdef RSX_FUNCTION_MACROS

#if RSX_UNSAFE
	#define RSX_FUNC(func)				rsx##func##Unsafe
#else
	#define RSX_FUNC(func)				rsx##func
#endif

#if RSX_INTERNAL || defined(RSX_BUFFER_INTERNAL)

#if RSX_UNSAFE
	#define RSX_FUNC_INTERNAL(func)		__rsx##func##Unsafe
	#define RSX_CONTEXT_CURRENT_BEGIN(count) do {} while(0)	
#elif defined(__SPU__)
	/* SPU: the checked rule shared with the native writers
	 * (cell/gcm/ps3tc_gcm_spu_room.h): NULL callback, a non-zero return, or a
	 * zero return without room all refuse; no current + count is formed.  The
	 * macro only checks: the writer's RSX_CONTEXT_CURRENT_END advances
	 * current once. */
	#include <cell/gcm/ps3tc_gcm_spu_room.h>
	#define RSX_FUNC_INTERNAL(func)		__rsx##func
	#define RSX_CONTEXT_CURRENT_BEGIN(count) do { if(!PS3TC_GCM_SPU_MAKE_ROOM(context,(count))) return; } while(0)
#else
#ifdef RSX_BUFFER_INTERNAL
	/* buffer.c preflights the packet it will wait for. The slow path
	 * lives in commands.c alongside the checked emitters. */
	s32 rsxContextCallback(gcmContextData *context,u32 count);
#else
	s32 __attribute__((noinline)) rsxContextCallback(gcmContextData *context,u32 count)
	{
		/* The Cell target compiler calls compact [entry32, toc32] descriptors.
		 * A real call gives it ownership of argument homes and saved state,
		 * and exposes the callback's context updates to the optimizer. */
#ifdef PS3TC_PROF_AUTO
        extern void ps3dk_prof__fifo_account_check_context(void *);
        ps3dk_prof__fifo_account_check_context(context);
#endif
		if (!context->callback) return -1;
		s32 result = context->callback(context, count);
		if (result != 0) return result;

		/* A successful callback can switch buffers. Check the new range
		 * without forming a pointer past its end. */
		u32 *current = context->current;
		u32 *end = context->end;
		if (!current || !end || end < current ||
		    count > (u32)(end - current)) return -1;
		return 0;
	}
#endif
	
	#define RSX_FUNC_INTERNAL(func)		__rsx##func
	#define RSX_CONTEXT_CURRENT_BEGIN(count) do { \
		if((context->current + (count)) > context->end) { \
			if(rsxContextCallback(context,(count))!=0) return; \
		} \
	} while(0)
#endif

#endif

#endif

#ifndef RSX_FUNCTION_MACROS
#undef RSX_CONTEXT_CURRENT_BEGIN
#undef RSX_FUNC
#undef RSX_FUNC_INTERNAL
#endif
