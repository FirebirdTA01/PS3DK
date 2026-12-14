/*
 * sbrk.c — newlib sbrk backing store: a heap that grows on demand.
 *
 * At start-up the runtime reserves address space for the heap (one
 * sys_mmapper_allocate_address reservation) but takes no memory.  As the
 * break moves past the memory mapped so far, sbrk allocates memory in
 * whole pages of the process's malloc page size (the malloc_pagesize field
 * of the application's process parameters, 1 MiB by default) and maps it at
 * the top of the mapped region, so the heap stays contiguous.  Memory is
 * never unmapped: a lower break leaves its pages mapped, for malloc to reuse.
 *
 * The heap grows until the user memory runs out, or up to the limit an
 * application sets with PS3TC_HEAP_SIZE.  The first refused growth writes
 * one diagnostic directly to Lv-2 without allocating.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 PS3 Custom Toolchain Contributors
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/reent.h>
#include <sys/types.h>
/* The installed TTY header still imports legacy ppu-lv2 macros. Import it
 * first so sys/lv2_syscall.h's first-include-wins guard avoids redefinitions. */
#include <sys/tty.h>
#include <sys/memory.h>
#include <sys/lv2errno.h>
#include <sys/syscalls.h>
#include <sys/heap_config.h>
#include <sys/process.h>

/* ------------------------------------------------------------------ *
 * Configuration
 * ------------------------------------------------------------------ */

/* Address reservations come in whole 256 MiB units, which also covers all
 * the user memory a process can have. */
#define SBRK_RESERVE_UNIT UINT64_C(0x10000000)

/* No application limit: the heap grows until the user memory runs out.
 * PS3TC_HEAP_SIZE defines a strong __ps3tc_heap_size with a byte limit. */
#define SBRK_NO_LIMIT UINT64_MAX
const uint64_t __ps3tc_heap_size __attribute__((weak)) = SBRK_NO_LIMIT;

/* The application's process parameters (SYS_PROCESS_PARAM), when it has
 * them: malloc_pagesize picks the heap's page size. */
extern const sys_process_param_t __sys_process_param __attribute__((weak));

/* ------------------------------------------------------------------ *
 * Heap state — protected by newlib's internal malloc lock.
 * ------------------------------------------------------------------ */

static int            __sbrk_ready;          /* 1 after successful init */
static char          *__sbrk_base;           /* start of the reservation */
static char          *__sbrk_mapped;         /* end of the memory mapped so far */
static char          *__sbrk_end;            /* base + limit: the break never passes it */
static char          *__sbrk_cur;            /* current break */
static uint32_t       __sbrk_limit;          /* bytes the heap may grow to */
static uint32_t       __sbrk_page;           /* malloc page size in bytes */
static uint64_t       __sbrk_page_flag;      /* SYS_MEMORY_PAGE_SIZE_* for it */
static int            __sbrk_exhaustion_reported;

/* Startup has no allocator yet; sbrk failure runs under malloc's lock.
 * Neither path may call printf/snprintf/write or allocate memory. */
static char heap_message[256];
static unsigned heap_message_length;

static void heap_text(const char *text)
{
	while (*text && heap_message_length < sizeof(heap_message) - 1)
		heap_message[heap_message_length++] = *text++;
}

static void heap_number(uint64_t value)
{
	char digits[20];
	unsigned count = 0;
	do {
		digits[count++] = (char)('0' + value % 10);
		value /= 10;
	} while (value);
	while (count && heap_message_length < sizeof(heap_message) - 1)
		heap_message[heap_message_length++] = digits[--count];
}

static void heap_hex(uint32_t value)
{
	static const char hex[] = "0123456789abcdef";
	heap_text("0x");
	for (int shift = 28; shift >= 0; shift -= 4)
		if (heap_message_length < sizeof(heap_message) - 1)
			heap_message[heap_message_length++] = hex[(value >> shift) & 15];
}

static void heap_write_message(void)
{
	u32 written;
	heap_text("\n");
	(void)sysTtyWrite(2, heap_message, heap_message_length, &written);
}

static void __attribute__((noreturn))
heap_startup_failure(uint64_t requested, uint64_t rounded, uint32_t error, const char *reason)
{
	heap_message_length = 0;
	heap_text("PS3TC heap: startup failure requested="); heap_number(requested);
	heap_text(" rounded="); heap_number(rounded);
	heap_text(" error="); heap_hex(error);
	heap_text(" reason="); heap_text(reason);
	heap_write_message();
	/* The syscall table is not wired until constructor 84. Exit directly. */
	sysProcessExit(1);
	__builtin_trap();
}

/* reason: "limit" (PS3TC_HEAP_SIZE reached) or "memory" (the system refused
 * more memory; error is its code). */
static void heap_exhausted(ptrdiff_t increment, const char *reason, uint32_t error)
{
	if (__sbrk_exhaustion_reported) return;
	__sbrk_exhaustion_reported = 1;
	heap_message_length = 0;
	heap_text("PS3TC heap: exhausted increment=");
	if (increment < 0) {
		heap_text("-");
		heap_number((uint64_t)(-(increment + 1)) + 1);
	} else {
		heap_number((uint64_t)increment);
	}
	heap_text(" break="); heap_number((uint64_t)(__sbrk_cur - __sbrk_base));
	heap_text(" mapped="); heap_number((uint64_t)(__sbrk_mapped - __sbrk_base));
	heap_text(" capacity="); heap_number(__sbrk_limit);
	heap_text(" reason="); heap_text(reason);
	if (error) {
		heap_text(" error="); heap_hex(error);
	}
	heap_write_message();
}

/* ------------------------------------------------------------------ *
 * Init
 * ------------------------------------------------------------------ */

/* Start-up ladder, all in the implementation-reserved range below libstdc++'s
   own constructors (90 and 98 in GCC 16): heap 83, syscall table 84 (crt1.c),
   newlib's lock-creation lock 85 (newlib patch 0004), finalization 86
   (crt1.c).  User constructors (101 and up) and libstdc++'s therefore see a
   ready runtime; implementation constructors below 83 do not. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wprio-ctor-dtor"
static void sbrk_init(void) __attribute__((constructor(83)));
#pragma GCC diagnostic pop
static void
sbrk_init(void)
{
	sys_addr_t addr;
	/* Read the link-selected definitions, not folded weak initializers. */
	uint64_t requested = *(const volatile uint64_t *)&__ps3tc_heap_size;
	const sys_process_param_t *param = &__sys_process_param;
	uint32_t pagesize = param ? *(const volatile uint32_t *)&param->malloc_pagesize : 0;

	if (pagesize == SYS_PROCESS_PARAM_MALLOC_PAGE_SIZE_64K) {
		__sbrk_page = 0x10000;
		__sbrk_page_flag = SYS_MEMORY_PAGE_SIZE_64K;
	} else {
		/* 1 MiB, also for a missing record or MALLOC_PAGE_SIZE_NONE */
		__sbrk_page = 0x100000;
		__sbrk_page_flag = SYS_MEMORY_PAGE_SIZE_1M;
	}

	uint64_t limit, reserve;
	if (requested == SBRK_NO_LIMIT) {
		limit = SBRK_RESERVE_UNIT;
		reserve = SBRK_RESERVE_UNIT;
	} else {
		/* PS3TC_HEAP_SIZE: an upper limit in bytes, rounded up to whole
		 * 1 MiB units (whatever the page size, as before). */
		if (!requested || requested > UINT64_MAX - (UINT64_C(0x100000) - 1))
			heap_startup_failure(requested, 0, EINVAL, "invalid-size");
		limit = (requested + 0xfffff) & ~UINT64_C(0xfffff);
		if (limit > UINT32_MAX - (SBRK_RESERVE_UNIT - 1) || limit > (uint64_t)PTRDIFF_MAX)
			heap_startup_failure(requested, limit, EINVAL, "size-out-of-range");
		reserve = (limit + SBRK_RESERVE_UNIT - 1) & ~(SBRK_RESERVE_UNIT - 1);
	}
	s32 ret = sys_mmapper_allocate_address((uint32_t)reserve,
		__sbrk_page_flag | SYS_MEMORY_ACCESS_RIGHT_ANY, 0, &addr);
	if (ret)
		heap_startup_failure(requested, limit, (uint32_t)ret, "address-reservation");
	if ((uintptr_t)addr > UINTPTR_MAX - (uintptr_t)reserve)
		heap_startup_failure(requested, limit, EINVAL, "address-overflow");

	__sbrk_base   = (char *)(uintptr_t)addr;
	__sbrk_mapped = __sbrk_base;
	__sbrk_cur    = __sbrk_base;
	__sbrk_end    = __sbrk_base + (size_t)limit;
	__sbrk_limit  = (uint32_t)limit;
	__sbrk_ready  = 1;
}

/* The heap's upper limit in bytes: the PS3TC_HEAP_SIZE request rounded up to
 * whole 1 MiB units, or the size of the address reservation when the
 * application sets no limit; 0 before the runtime is ready.  Memory is taken
 * from the system only as the heap grows. */
uint64_t
__ps3tc_heap_capacity(void)
{
	return __sbrk_ready ? (uint64_t)__sbrk_limit : 0;
}

/* Other PPU threads can still use malloc storage while the exiting thread
 * runs finalizers. Keep the heap mapped until Lv-2 tears down the process;
 * no .fini callback may unmap it early. */

/* ------------------------------------------------------------------ *
 * sbrk — newlib backing store
 * ------------------------------------------------------------------ */

caddr_t
__librt_sbrk_r(struct _reent *ptr, ptrdiff_t incr)
{
	if (!__sbrk_ready) {
		ptr->_errno = ENOMEM;
		return (caddr_t)-1;
	}

	if (incr >= 0) {
		if ((uint64_t)incr > (uint64_t)(__sbrk_end - __sbrk_cur)) {
			/* Check distances before forming any potentially invalid pointer. */
			ptr->_errno = ENOMEM;
			heap_exhausted(incr, "limit", 0);
			return (caddr_t)-1;
		}
		if (__sbrk_cur + incr > __sbrk_mapped) {
			uint64_t needed = (uint64_t)(__sbrk_cur + incr - __sbrk_mapped);
			uint64_t grow = (needed + __sbrk_page - 1) & ~(uint64_t)(__sbrk_page - 1);
			if (grow > (uint64_t)(__sbrk_end - __sbrk_mapped))
				grow = (uint64_t)(__sbrk_end - __sbrk_mapped);
			sys_memory_t mem;
			int ret = sys_mmapper_allocate_memory((size_t)grow, __sbrk_page_flag, &mem);
			if (ret) {
				ptr->_errno = ENOMEM;
				heap_exhausted(incr, "memory", (uint32_t)ret);
				return (caddr_t)-1;
			}
			ret = sys_mmapper_map_memory((sys_addr_t)(uintptr_t)__sbrk_mapped, mem,
			                             SYS_MEMORY_PROT_READ_WRITE);
			if (ret) {
				(void)sys_mmapper_free_memory(mem);
				ptr->_errno = ENOMEM;
				heap_exhausted(incr, "memory", (uint32_t)ret);
				return (caddr_t)-1;
			}
			__sbrk_mapped += grow;
		}
		char *old = __sbrk_cur;
		__sbrk_cur += incr;
		return (caddr_t)old;
	} else {
		/* incr < 0: lower the break; its pages stay mapped for reuse. */
		uint64_t decrease = (uint64_t)(-(incr + 1)) + 1;
		uint64_t used = (uint64_t)(__sbrk_cur - __sbrk_base);
		__sbrk_cur = decrease > used ? __sbrk_base : __sbrk_cur - (size_t)decrease;
		return (caddr_t)__sbrk_cur;
	}
}
