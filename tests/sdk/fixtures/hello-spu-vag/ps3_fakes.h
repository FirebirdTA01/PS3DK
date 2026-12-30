/* The PS3 calls of hello-spu-vag, answered by tests/sdk/hello-spu-vag-host.c. */
#ifndef PS3_FAKES_H
#define PS3_FAKES_H

#include <errno.h>
#include <stdint.h>

#define SYS_SPU_IMAGE_DIRECT                        1u
#define SPU_THREAD_ATTR_NONE                        0u
#define SYS_SPU_THREAD_EVENT_USER                   1u
#define SYS_SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT  2

typedef uint32_t sys_event_queue_t, sys_spu_thread_group_t, sys_spu_thread_t;
typedef struct { uint32_t type; } sys_event_queue_attr_t, sys_spu_image_t;
typedef struct { uint64_t source, data_1, data_2, data_3; } sys_event_t;
typedef struct { const char *name; uint32_t nsize, option; } sys_spu_thread_group_attribute_t, sys_spu_thread_attribute_t;
typedef struct { uint64_t arg1, arg2, arg3, arg4; } sys_spu_thread_argument_t;
#define sys_event_queue_attribute_initialize(a)  ((a).type = 1u)

int sys_spu_initialize(uint32_t spus, uint32_t raw);
int sys_event_queue_create(sys_event_queue_t *q, sys_event_queue_attr_t *attr, uint64_t key, int size);
int sys_event_queue_destroy(sys_event_queue_t q, int mode);
int sys_event_queue_receive(sys_event_queue_t q, sys_event_t *event, uint64_t timeout);
int sys_spu_image_import(sys_spu_image_t *image, const void *elf, uint32_t type);
int sys_spu_image_close(sys_spu_image_t *image);
int sys_spu_thread_group_create(sys_spu_thread_group_t *g, uint32_t n, uint32_t prio, sys_spu_thread_group_attribute_t *a);
int sys_spu_thread_group_start(sys_spu_thread_group_t g);
int sys_spu_thread_group_terminate(sys_spu_thread_group_t g, int value);
int sys_spu_thread_group_join(sys_spu_thread_group_t g, int *cause, int *status);
int sys_spu_thread_group_destroy(sys_spu_thread_group_t g);
int sys_spu_thread_initialize(sys_spu_thread_t *t, sys_spu_thread_group_t g, uint32_t n, sys_spu_image_t *image,
                              sys_spu_thread_attribute_t *attr, sys_spu_thread_argument_t *arg);
int sys_spu_thread_connect_event(sys_spu_thread_t t, sys_event_queue_t q, uint32_t type, uint8_t port);
int sys_spu_thread_write_spu_mb(sys_spu_thread_t t, uint32_t value);
uint64_t sys_time_get_system_time(void);

uint64_t sys_time_get_timebase_frequency(void);

/* main.c: files, the XMB */
#define SYS_PROCESS_PARAM(priority, stack)          struct process_param
#define CELL_FS_SUCCEEDED                           0
#define CELL_FS_O_RDONLY                            0
#define CELL_SYSUTIL_REQUEST_EXITGAME               0x0101u
typedef struct { uint64_t st_size; } CellFsStat;
int cellFsOpen(const char *path, int flags, int *fd, const void *arg, uint64_t size);
int cellFsFstat(int fd, CellFsStat *st);
int cellFsRead(int fd, void *to, uint64_t size, uint64_t *got);
int cellFsClose(int fd);
int cellSysutilRegisterCallback(int slot, void (*fn)(uint64_t, uint64_t, void *), void *user);
int cellSysutilUnregisterCallback(int slot);
int cellSysutilCheckCallback(void);

/* the SPU side */
int sys_spu_thread_throw_event(uint8_t port, uint32_t data0, uint32_t data1);
_Noreturn void sys_spu_thread_exit(int status);

#endif /* PS3_FAKES_H */
