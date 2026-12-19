/* Legacy PRX types.  Includes <lv2/prx.h> for the calls, and each header
 * has its own guard, so either can be included first.
 *
 * The user-pointer fields of the module list and module info records are
 * 32-bit effective addresses: real pointers on ILP32, u32 on LP64. */
#ifndef __SYS_PRX_H__
#define __SYS_PRX_H__

#include <stddef.h>
#include <ppu-types.h>
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYS_PRX_RESIDENT                         0
#define SYS_PRX_NO_RESIDENT                      1

#define SYS_PRX_START_OK                         0

#define SYS_PRX_STOP_SUCCESS                     0
#define SYS_PRX_STOP_OK                          0
#define SYS_PRX_STOP_FAIL                        1

#define SYS_PRX_MODULE_FILENAME_SIZE             512

#define SYS_PRX_PROCESS_ELF_ID                   0

#define SYS_PRX_LOAD_MODULE_FLAGS_VALIDMASK     0x0000000000000001
#define SYS_PRX_LOAD_MODULE_FLAGS_FIXEDADDR     0x0000000000000001

typedef s32 sysPrxId;
typedef u64 sysPrxFlags;

typedef struct _sys_prx_segment_info {
    u64 base;
    /* filesz / filesize (and memsz / memsize) are the same storage: the system
     * ABI spells these filesz/memsz, the old spelling is kept as an alias so
     * both continue to compile. Anonymous unions keep the layout identical. */
    __extension__ union { u64 filesz; u64 filesize; };
    __extension__ union { u64 memsz;  u64 memsize; };
    u64 index;
    u64 type;
} sysPrxSegmentInfo;

typedef s32 (*sys_prx_entry_t)(size_t args, void *argv);
typedef s32 (*sys_prx_entry_pe_t)(u64 entry, size_t args, void *argv);

typedef struct _sys_prx_start_option {
    u64 size;
} sysPrxStartOption;

typedef struct _sys_prx_stop_option {
    u64 size;
} sysPrxStopOption;

typedef struct _sys_prx_load_module_option {
    u64 size;
} sysPrxLoadModuleOption;

typedef struct _sys_prx_load_module_list_option {
    u64 size;
} sysPrxLoadModuleListOption;

typedef struct _sys_prx_start_module_option {
    u64 size;
} sysPrxStartModuleOption;

typedef struct _sys_prx_stop_module_option {
    u64 size;
} sysPrxStopModuleOption;

typedef struct _sys_prx_unload_module_option {
    u64 size;
} sysPrxUnloadModuleOption;

typedef struct _sys_prx_register_module_option {
    u64 size;
} sysPrxRegisterModuleOption;

typedef struct _sys_prx_get_module_id_by_name_option {
    u64 size;
} sysPrxGetModuleIdByNameOption;

#ifdef __LP64__
typedef u32 sysPrxUserPchar;
typedef u32 sysPrxUserSegmentVector;
typedef u32 sysPrxUserPprxId;
typedef u32 sysPrxUserPconstVoid;
typedef u32 sysPrxUserPstopLevel;
#else
typedef char *sysPrxUserPchar;
typedef sysPrxSegmentInfo *sysPrxUserSegmentVector;
typedef sysPrxId *sysPrxUserPprxId;
typedef const void *sysPrxUserPconstVoid;
typedef const void *sysPrxUserPstopLevel;
#endif
/* Earlier spelling of sysPrxUserPchar, kept for existing code. */
typedef sysPrxUserPchar sysPrxUser_pchar;

typedef struct sys_prx_get_module_list_t {
    u64 size;
    u32 max;
    u32 count;
    sysPrxUserPprxId idlist;
    sysPrxUserPstopLevel levellist;
} sysPrxModuleList;

typedef struct sys_prx_module_info_t {
    u64 size;
    char name[30];
    char version[2];
    u32 modattribute;
    u32 start_entry;
    u32 stop_entry;
    u32 all_segments_num;
    sysPrxUserPchar filename;
    u32 filename_size;
    sysPrxUserSegmentVector segments;
    u32 segments_num;
} sysPrxModuleInfo;

#ifdef __cplusplus
}
#endif

#include <lv2/prx.h>

/* Cell names.  The types are the structures above.  The sysPrxForUser
 * stub library exports every call under both its sys_prx_* name and the
 * older sysPrx* name, so both spellings link. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef sysPrxId sys_prx_id_t;
typedef sysPrxFlags sys_prx_flags_t;
typedef sysPrxSegmentInfo sys_prx_segment_info_t;
typedef sysPrxStartOption sys_prx_start_option_t;
typedef sysPrxStopOption sys_prx_stop_option_t;
typedef sysPrxLoadModuleOption sys_prx_load_module_option_t;
typedef sysPrxLoadModuleListOption sys_prx_load_module_list_option_t;
typedef sysPrxStartModuleOption sys_prx_start_module_option_t;
typedef sysPrxStopModuleOption sys_prx_stop_module_option_t;
typedef sysPrxUnloadModuleOption sys_prx_unload_module_option_t;
typedef sysPrxRegisterModuleOption sys_prx_register_module_option_t;
typedef sysPrxGetModuleIdByNameOption sys_prx_get_module_id_by_name_option_t;
typedef sysPrxModuleList sys_prx_get_module_list_t;
typedef sysPrxModuleInfo sys_prx_module_info_t;
typedef sysPrxUserPchar sys_prx_user_pchar_t;
typedef sysPrxUserSegmentVector sys_prx_user_segment_vector_t;
typedef sysPrxUserPprxId sys_prx_user_p_prx_id_t;
typedef sysPrxUserPconstVoid sys_prx_user_p_const_void_t;
typedef sysPrxUserPstopLevel sys_prx_user_p_stop_level_t;

#define SYS_PRX_STOP_FAILED SYS_PRX_STOP_FAIL

/* Library export/import records as a PRX lays them out (32-bit addresses), the relocation types a
 * PRX's link records use, and the v2 module info that also reports a module's libent/libstub
 * tables. */
#define SYS_PRX_LIB_OPD_IMPORT          0x2000

#define SYS_PRX_R_PPC_ADDR32            1   /* 32-bit absolute address */
#define SYS_PRX_R_PPC_ADDR16_LO         4   /* low 16 bits of an absolute address */
#define SYS_PRX_R_PPC_ADDR16_HI         5   /* high 16 bits */
#define SYS_PRX_R_PPC_ADDR16_HA         6   /* high 16 bits, adjusted for a signed low half */
#define SYS_PRX_R_PPC64_ADDR32          SYS_PRX_R_PPC_ADDR32
#define SYS_PRX_R_PPC64_ADDR16_LO       SYS_PRX_R_PPC_ADDR16_LO
#define SYS_PRX_R_PPC64_ADDR16_HI       SYS_PRX_R_PPC_ADDR16_HI
#define SYS_PRX_R_PPC64_ADDR16_HA       SYS_PRX_R_PPC_ADDR16_HA
#define SYS_PRX_R_PPC64_ADDR64          38  /* doubleword: S + A */
#define SYS_PRX_VARLINK_TERMINATE32     0x00000000

typedef struct sys_prx_link32_t {
    uint32_t type;
    uint32_t address;
    uint32_t addend;
} sys_prx_link32_t;

typedef struct sys_prx_libent32_t {
    unsigned char  structsize;
    unsigned char  reserved1[1];
    unsigned short version;
    unsigned short attribute;
    unsigned short nfunc;
    unsigned short nvar;
    unsigned short ntls;
    unsigned char  hashinfo;
    unsigned char  hashinfo2;
    unsigned char  reserved2[1];
    unsigned char  nidaltsets;
    uint32_t libname;
    uint32_t nidtable;
    uint32_t addtable;
} sys_prx_libent32_t;

typedef struct sys_prx_libstub32_t {
    unsigned char  structsize;
    unsigned char  reserved1[1];
    unsigned short version;
    unsigned short attribute;
    unsigned short nfunc;
    unsigned short nvar;
    unsigned short ntls;
    unsigned char  reserved2[4];
    uint32_t libname;
    uint32_t func_nidtable;
    uint32_t func_table;
    uint32_t var_nidtable;
    uint32_t var_table;
    uint32_t tls_nidtable;
    uint32_t tls_table;
} sys_prx_libstub32_t;

/* A user pointer in the system's 32-bit address space: a plain 32-bit value under LP64. */
#ifdef __LP64__
typedef uint32_t sys_prx_user_libent_addr_t;
typedef uint32_t sys_prx_user_libstub_addr_t;
#else
typedef sys_prx_libent32_t  *sys_prx_user_libent_addr_t;
typedef sys_prx_libstub32_t *sys_prx_user_libstub_addr_t;
#endif

typedef struct sys_prx_module_info_v2_t {
    uint64_t size;
    char name[30];
    char version[2];
    uint32_t modattribute;
    uint32_t start_entry;
    uint32_t stop_entry;
    uint32_t all_segments_num;
    sys_prx_user_pchar_t filename;
    uint32_t filename_size;
    sys_prx_user_segment_vector_t segments;
    uint32_t segments_num;
    sys_prx_user_libent_addr_t libent_addr;
    uint32_t libent_size;
    sys_prx_user_libstub_addr_t libstub_addr;
    uint32_t libstub_size;
} sys_prx_module_info_v2_t;

/* offset: a 64-bit file offset; container: a sys_memory_container_t */
sys_prx_id_t sys_prx_load_module(const char *path, uint64_t flags, sys_prx_load_module_option_t *opt);
sys_prx_id_t sys_prx_load_module_on_memcontainer(const char *path, uint32_t container, uint64_t flags,
                                                 sys_prx_load_module_option_t *opt);
sys_prx_id_t sys_prx_load_module_by_fd(int fd, int64_t offset, uint64_t flags, sys_prx_load_module_option_t *opt);
sys_prx_id_t sys_prx_load_module_on_memcontainer_by_fd(int fd, int64_t offset, uint32_t container, uint64_t flags,
                                                       sys_prx_load_module_option_t *opt);
int sys_prx_load_module_list(int n, const char **pathList, uint64_t flags,
                             sys_prx_load_module_list_option_t *opt, sys_prx_id_t *idList);
int sys_prx_load_module_list_on_memcontainer(int n, const char **pathList, uint32_t container, uint64_t flags,
                                             sys_prx_load_module_list_option_t *opt, sys_prx_id_t *idList);
int sys_prx_start_module(sys_prx_id_t id, size_t args, void *argp, int *modres, sys_prx_flags_t flags,
                         sys_prx_start_module_option_t *opt);
int sys_prx_stop_module(sys_prx_id_t id, size_t args, void *argp, int *modres, sys_prx_flags_t flags,
                        sys_prx_stop_module_option_t *opt);
int sys_prx_unload_module(sys_prx_id_t id, sys_prx_flags_t flags, const sys_prx_unload_module_option_t *opt);
int sys_prx_get_module_list(sys_prx_flags_t flags, sys_prx_get_module_list_t *info);
int sys_prx_get_module_info(sys_prx_id_t id, sys_prx_flags_t flags, sys_prx_module_info_t *info);
sys_prx_id_t sys_prx_get_module_id_by_name(const char *name, sys_prx_flags_t flags,
                                           sys_prx_get_module_id_by_name_option_t *opt);
sys_prx_id_t sys_prx_get_module_id_by_address(void *addr);
sys_prx_id_t sys_prx_get_my_module_id(void);
/* sys_prx_version is a module variable read through its import slot;
 * it cannot be redeclared as extern int in user code. */
extern volatile const uint32_t sys_prx_version_vslot;
#define sys_prx_version (*(int *)(uintptr_t)sys_prx_version_vslot)
int sys_prx_register_module(const sys_prx_register_module_option_t *opt);
sys_addr_t sys_prx_get_ppu_guid(sys_prx_id_t id);
int sys_prx_register_library(void *libEnt);
int sys_prx_unregister_library(void *libEnt);

/* older spellings of the calls <lv2/prx.h> does not declare */
sys_addr_t sysPrxGetPpuGuid(sysPrxId id);
sysPrxId sysPrxLoadModuleByFd(int fd, int64_t offset, sysPrxFlags flags, sysPrxLoadModuleOption *opt);
sysPrxId sysPrxLoadModuleOnMemcontainer(const char *path, uint32_t container, sysPrxFlags flags,
                                        sysPrxLoadModuleOption *opt);
sysPrxId sysPrxLoadModuleOnMemcontainerByFd(int fd, int64_t offset, uint32_t container, sysPrxFlags flags,
                                            sysPrxLoadModuleOption *opt);
s32 sysPrxLoadModuleList(int n, const char **pathList, sysPrxFlags flags, sysPrxLoadModuleListOption *opt,
                         sysPrxId *idList);
s32 sysPrxLoadModuleListOnMemcontainer(int n, const char **pathList, uint32_t container, sysPrxFlags flags,
                                       sysPrxLoadModuleListOption *opt, sysPrxId *idList);
sysPrxId sysPrxGetModuleIdByAddress(void *addr);
sysPrxId sysPrxGetModuleId(void);

/* ---- provisional internal LV2 PRX register interfaces -------------- */

/* LV2 syscall numbers (ps3dev/PSL1GHT@dd4e8c9be744 ppu/include/lv2/syscalls.h:
 * L207,L210-L212,L217-L218; RPCS3/rpcs3@ee50b804ac62 lv2.cpp:L531,L534-L536,L544-L545). */
#define SYS_PRX_QUERY_MODULE    485
#define SYS_PRX_LINK_LIBRARY    488
#define SYS_PRX_UNLINK_LIBRARY  489
#define SYS_PRX_QUERY_LIBRARY   490
#define SYS_PRX_START           498
#define SYS_PRX_STOP            499

/*
 * _sys_prx_query_module (LV2 syscall 485, provisional register interface).
 * Project-chosen raw six-register form (RPCS3 declares a 0-arg stub).
 * Pinned sources: PSL1GHT@dd4e8c9be744 syscalls.h:L207;
 * RPCS3@ee50b804ac62 lv2.cpp:L531, sys_prx.h:L262.
 */
LV2_SYSCALL _sys_prx_query_module(uint64_t a1, uint64_t a2, uint64_t a3,
                                  uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_PRX_QUERY_MODULE, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * _sys_prx_link_library (LV2 syscall 488, provisional register interface).
 * Project-chosen raw six-register form (RPCS3 declares a 0-arg stub).
 * Pinned sources: PSL1GHT@dd4e8c9be744 syscalls.h:L210;
 * RPCS3@ee50b804ac62 lv2.cpp:L534, sys_prx.h:L265.
 */
LV2_SYSCALL _sys_prx_link_library(uint64_t a1, uint64_t a2, uint64_t a3,
                                  uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_PRX_LINK_LIBRARY, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * _sys_prx_unlink_library (LV2 syscall 489, provisional register interface).
 * Project-chosen raw six-register form (RPCS3 declares a 0-arg stub).
 * Pinned sources: PSL1GHT@dd4e8c9be744 syscalls.h:L211;
 * RPCS3@ee50b804ac62 lv2.cpp:L535, sys_prx.h:L266.
 */
LV2_SYSCALL _sys_prx_unlink_library(uint64_t a1, uint64_t a2, uint64_t a3,
                                    uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_PRX_UNLINK_LIBRARY, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * _sys_prx_query_library (LV2 syscall 490, provisional register interface).
 * Project-chosen raw six-register form (RPCS3 declares a 0-arg stub).
 * Pinned sources: PSL1GHT@dd4e8c9be744 syscalls.h:L212;
 * RPCS3@ee50b804ac62 lv2.cpp:L536, sys_prx.h:L267.
 */
LV2_SYSCALL _sys_prx_query_library(uint64_t a1, uint64_t a2, uint64_t a3,
                                   uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_PRX_QUERY_LIBRARY, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * _sys_prx_start (LV2 syscall 498, provisional register interface).
 * Project-chosen raw six-register form (RPCS3 declares a 0-arg stub).
 * Pinned sources: PSL1GHT@dd4e8c9be744 syscalls.h:L217;
 * RPCS3@ee50b804ac62 lv2.cpp:L544, sys_prx.h:L272.
 */
LV2_SYSCALL _sys_prx_start(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_PRX_START, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

/*
 * _sys_prx_stop (LV2 syscall 499, provisional register interface).
 * Project-chosen raw six-register form (RPCS3 declares a 0-arg stub).
 * Pinned sources: PSL1GHT@dd4e8c9be744 syscalls.h:L218;
 * RPCS3@ee50b804ac62 lv2.cpp:L545, sys_prx.h:L273.
 */
LV2_SYSCALL _sys_prx_stop(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    lv2syscall6(SYS_PRX_STOP, a1, a2, a3, a4, a5, a6);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

/* SYS_MODULE_INFO, SYS_MODULE_START and SYS_MODULE_STOP: a module source
 * includes this header for them. */
#include <sys/moduleexport.h>

#endif /* __SYS_PRX_H__ */
