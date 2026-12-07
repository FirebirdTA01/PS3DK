/*
 * lv2-internal-3-test.c - compile-time and syscall-number checks for Batch 3
 * internal LV2 syscalls:
 *   <sys/prx.h>: syscalls 485, 488, 489, 490, 498, 499
 *   <sys/rsx.h>: syscalls 666-677
 *
 * Compiled by lv2-internal-3-test.sh in C (gnu99, c11) and C++ (c++17) for
 * both ILP32 and LP64 with -O2 -Wall -Wextra -Werror.  All 18 call_* functions
 * are disassembled to confirm each wrapper loads the expected syscall number
 * into r11 before `sc`.
 */
#include <sys/prx.h>
#include <sys/rsx.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

CHECK(SYS_PRX_QUERY_MODULE == 485 &&
      SYS_PRX_LINK_LIBRARY == 488 &&
      SYS_PRX_UNLINK_LIBRARY == 489 &&
      SYS_PRX_QUERY_LIBRARY == 490 &&
      SYS_PRX_START == 498 &&
      SYS_PRX_STOP == 499,
      "PRX internal syscall numbers");

CHECK(SYS_RSX_DEVICE_OPEN == 666 &&
      SYS_RSX_DEVICE_CLOSE == 667 &&
      SYS_RSX_MEMORY_ALLOCATE == 668 &&
      SYS_RSX_MEMORY_FREE == 669 &&
      SYS_RSX_CONTEXT_ALLOCATE == 670 &&
      SYS_RSX_CONTEXT_FREE == 671 &&
      SYS_RSX_CONTEXT_IOMAP == 672 &&
      SYS_RSX_CONTEXT_IOUNMAP == 673 &&
      SYS_RSX_CONTEXT_ATTRIBUTE == 674 &&
      SYS_RSX_DEVICE_MAP == 675 &&
      SYS_RSX_DEVICE_UNMAP == 676 &&
      SYS_RSX_ATTRIBUTE == 677,
      "RSX internal syscall numbers");

#ifdef __cplusplus
extern "C" {
#endif

int call_prx_query_module(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    return _sys_prx_query_module(a1, a2, a3, a4, a5, a6);
}

int call_prx_link_library(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    return _sys_prx_link_library(a1, a2, a3, a4, a5, a6);
}

int call_prx_unlink_library(uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    return _sys_prx_unlink_library(a1, a2, a3, a4, a5, a6);
}

int call_prx_query_library(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    return _sys_prx_query_library(a1, a2, a3, a4, a5, a6);
}

int call_prx_start(uint64_t a1, uint64_t a2, uint64_t a3,
                   uint64_t a4, uint64_t a5, uint64_t a6)
{
    return _sys_prx_start(a1, a2, a3, a4, a5, a6);
}

int call_prx_stop(uint64_t a1, uint64_t a2, uint64_t a3,
                  uint64_t a4, uint64_t a5, uint64_t a6)
{
    return _sys_prx_stop(a1, a2, a3, a4, a5, a6);
}

int call_rsx_device_open(void)
{
    return sys_rsx_device_open();
}

int call_rsx_device_close(void)
{
    return sys_rsx_device_close();
}

int call_rsx_memory_allocate(uint32_t *h, uint64_t *a, uint64_t s,
                             uint64_t f, uint64_t a5, uint64_t a6, uint64_t a7)
{
    return sys_rsx_memory_allocate(h, a, s, f, a5, a6, a7);
}

int call_rsx_memory_free(uint32_t h)
{
    return sys_rsx_memory_free(h);
}

int call_rsx_context_allocate(uint32_t *cid, uint64_t *dma, uint64_t *drv,
                              uint64_t *rep, uint64_t mc, uint64_t sm)
{
    return sys_rsx_context_allocate(cid, dma, drv, rep, mc, sm);
}

int call_rsx_context_free(uint32_t cid)
{
    return sys_rsx_context_free(cid);
}

int call_rsx_context_iomap(uint32_t cid, uint64_t io, uint64_t ea,
                           uint64_t sz, uint64_t fl)
{
    return sys_rsx_context_iomap(cid, io, ea, sz, fl);
}

int call_rsx_context_iounmap(uint32_t cid, uint64_t io, uint64_t sz)
{
    return sys_rsx_context_iounmap(cid, io, sz);
}

int call_rsx_context_attribute(uint32_t cid, uint32_t pkg, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    return sys_rsx_context_attribute(cid, pkg, a3, a4, a5, a6);
}

int call_rsx_device_map(uint64_t *addr, uint64_t *a2, uint32_t dev_id)
{
    return sys_rsx_device_map(addr, a2, dev_id);
}

int call_rsx_device_unmap(uint32_t dev_id)
{
    return sys_rsx_device_unmap(dev_id);
}

int call_rsx_attribute(uint32_t pkg, uint32_t a2, uint32_t a3,
                       uint32_t a4, uint32_t a5)
{
    return sys_rsx_attribute(pkg, a2, a3, a4, a5);
}

#ifdef __cplusplus
}
#endif
