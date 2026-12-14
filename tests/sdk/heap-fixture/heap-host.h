#ifndef PS3TC_HEAP_HOST_H
#define PS3TC_HEAP_HOST_H
#include <stddef.h>
#include <stdint.h>
typedef int32_t s32;
typedef uint32_t u32;
typedef uintptr_t sys_mem_addr_t;
typedef uintptr_t sys_addr_t;
typedef uint32_t sys_memory_t;
typedef char *caddr_t;
struct _reent { int _errno; };
typedef struct { uint32_t total_user_memory, available_user_memory; } sys_memory_info_t;
typedef struct {
    uint32_t size, magic, version, sdk_version;
    int32_t prio;
    uint32_t stacksize, malloc_pagesize, ppc_seg, crash_dump_param_addr;
} sys_process_param_t;
#define SYS_MEMORY_PAGE_SIZE_1M UINT64_C(0x400)
#define SYS_MEMORY_PAGE_SIZE_64K UINT64_C(0x200)
#define SYS_MEMORY_ACCESS_RIGHT_ANY UINT64_C(0xf)
#define SYS_MEMORY_PROT_READ_WRITE UINT64_C(0x40000)
#define SYS_PROCESS_PARAM_MALLOC_PAGE_SIZE_64K 0x00010000
int sys_mmapper_allocate_address(uint32_t, uint64_t, uint32_t, sys_addr_t *);
int sys_mmapper_allocate_memory(size_t, uint64_t, sys_memory_t *);
int sys_mmapper_map_memory(sys_addr_t, sys_memory_t, uint64_t);
int sys_mmapper_free_memory(sys_memory_t);
int sysTtyWrite(int, const void *, uint32_t, uint32_t *);
void sysProcessExit(int) __attribute__((noreturn));
#endif
