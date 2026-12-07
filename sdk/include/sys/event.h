/*! \file sys/event.h
 \brief Cell OS source-compat umbrella for the LV2 event-queue
        / event-flag / event-port / condition-variable surface.

  The system's <sys/event.h> bundles the entire LV2 sync syscall surface
  in one header.  Our PSL1GHT-shape SDK splits the same calls across
  <sys/event_queue.h>, <sys/cond.h>, <sys/sem.h>, <sys/mutex.h>, and
  <sys/synchronization.h>; PSL1GHT also names the entry points camelCase
  (sysEventQueueCreate) instead of the system's snake_case
  (sys_event_queue_create).  This umbrella:

    1. Pulls in the split headers so the entire surface is reachable
       through a single <sys/event.h>.
    2. Aliases the Cell-named struct types (sys_event_queue_attribute_t)
       onto our PSL1GHT-named ones (sys_event_queue_attr_t).
    3. Provides static-inline forwarders for the snake_case Cell OS names.
    4. Defines the SYS_EVENT_QUEUE_LOCAL / SYS_EVENT_PORT_LOCAL
       enumerator names the platform ABI uses.

  Source written against the system's monolithic <sys/event.h> compiles
  unchanged against this umbrella.
*/

#ifndef PS3TC_SYS_EVENT_H
#define PS3TC_SYS_EVENT_H

#include <errno.h>
#include <sys/event_queue.h>
#include <sys/cond.h>
#include <sys/sem.h>
#include <sys/mutex.h>
#include <sys/synchronization.h>
#include <sys/process.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- type aliases ------------------------------------------------ */
typedef sys_event_queue_attr_t  sys_event_queue_attribute_t;

/* ---- constants -------------------------------------------------- */
/* The IPC key of a queue private to the process (not a queue type:
 * SYS_PPU_QUEUE / SYS_SPU_QUEUE go in the attribute). */
#ifndef SYS_EVENT_QUEUE_LOCAL
# define SYS_EVENT_QUEUE_LOCAL  0x00
#endif

/* ---- snake_case forwarders -------------------------------------- */
static inline int sys_event_queue_create(sys_event_queue_t *eventQ,
                                         sys_event_queue_attribute_t *attr,
                                         sys_ipc_key_t key, int32_t size)
{
    return (int)sysEventQueueCreate(eventQ, attr, key, (s32)size);
}

static inline int sys_event_queue_destroy(sys_event_queue_t eventQ, int32_t mode)
{
    return (int)sysEventQueueDestroy(eventQ, (s32)mode);
}

/* sys_event_queue_receive now lives in <sys/event_queue.h>, which this
 * umbrella already includes; the symbol is therefore visible without
 * duplicating the body (two `static inline` bodies with the same name
 * in one translation unit would be a redefinition error). */

static inline int sys_event_queue_drain(sys_event_queue_t eventQ)
{
    return (int)sysEventQueueDrain(eventQ);
}

static inline int sys_event_port_create(sys_event_port_t *portId,
                                        int portType, uint64_t name)
{
    return (int)sysEventPortCreate(portId, portType, name);
}

static inline int sys_event_port_destroy(sys_event_port_t portId)
{
    return (int)sysEventPortDestroy(portId);
}

static inline int sys_event_port_send(sys_event_port_t portId,
                                      uint64_t data0, uint64_t data1,
                                      uint64_t data2)
{
    return (int)sysEventPortSend(portId, data0, data1, data2);
}

static inline int sys_event_port_connect_local(sys_event_port_t portId,
                                               sys_event_queue_t eventQ)
{
    return (int)sysEventPortConnectLocal(portId, eventQ);
}

static inline int sys_event_port_disconnect(sys_event_port_t portId)
{
    return (int)sysEventPortDisconnect(portId);
}

/* Non-blocking receive: copies up to `size` pending events into
 * event_array and stores how many in *number (syscall 131). */
static inline int sys_event_queue_tryreceive(sys_event_queue_t equeue_id,
                                             sys_event_t *event_array,
                                             int size, int *number)
{
    lv2syscall4(131, equeue_id, (u64)(uintptr_t)event_array, (u64)(s64)size,
                (u64)(uintptr_t)number);
    return_to_user_prog(int);
}

static inline void sys_event_queue_attribute_name_set(char attr_name[],
                                                      const char *name)
{
    __sys_sync_name_set(attr_name, name);
}

/* Syscall numbers and invalid ids. */
#define SYS_EVENT_QUEUE_CREATE          128
#define SYS_EVENT_QUEUE_DESTROY         129
#define SYS_EVENT_QUEUE_RECEIVE         130
#define SYS_EVENT_QUEUE_TRYRECEIVE      131
#define SYS_EVENT_QUEUE_DRAIN           133
#define SYS_EVENT_PORT_CREATE           134
#define SYS_EVENT_PORT_DESTROY          135
#define SYS_EVENT_PORT_CONNECT_LOCAL    136
#define SYS_EVENT_PORT_DISCONNECT       137
#define SYS_EVENT_PORT_SEND             138
#define SYS_EVENT_PORT_CONNECT_IPC      140
#define SYS_EVENT_QUEUE_ID_INVALID      0xFFFFFFFFU
#define SYS_EVENT_PORT_ID_INVALID       0xFFFFFFFFU
/* sys_event_queue_destroy() mode: destroy even with waiting threads. */
#define SYS_EVENT_QUEUE_DESTROY_FORCE   1

/*
 * sys_event_port_connect_ipc (LV2 syscall 140).
 * Connects an IPC event port `eport_id` to an inter-process event queue
 * identified by `ipc_key`.
 * Return codes: CELL_OK (0), EINVAL (ipc_key == 0 or non-IPC port),
 * ESRCH (unknown port or queue key), EISCONN (already connected), or EPERM.
 * Sources: PSL1GHT <lv2/syscalls.h> (SYSCALL_EVENT_PORT_CONNECT_IPC = 140);
 * RPCS3 Emu/Cell/lv2/sys_event.h (u32 eport_id, u64 ipc_key).
 */
LV2_SYSCALL sys_event_port_connect_ipc(sys_event_port_t eport_id,
                                       sys_ipc_key_t ipc_key)
{
    lv2syscall2(SYS_EVENT_PORT_CONNECT_IPC, (u64)eport_id, (u64)ipc_key);
    return_to_user_prog(s32);
}

/* sys_event_queue_attribute_initialize: macro form matching the
 * platform ABI's <sys/event.h> shape — takes the struct by value
 * and sets default attr_protocol = SYS_SYNC_PRIORITY, type = SYS_PPU_QUEUE,
 * name = "". */
#ifndef SYS_SYNC_PRIORITY
# define SYS_SYNC_PRIORITY  1
#endif
#ifndef SYS_PPU_QUEUE
# define SYS_PPU_QUEUE      SYS_EVENT_QUEUE_PPU
#endif
/* The queue type an SPU thread receives on (sys_spu_thread_bind_queue). */
#ifndef SYS_SPU_QUEUE
# define SYS_SPU_QUEUE      SYS_EVENT_QUEUE_SPU
#endif

#define sys_event_queue_attribute_initialize(x)        \
    do {                                               \
        (x).attr_protocol = SYS_SYNC_PRIORITY;         \
        (x).type          = SYS_PPU_QUEUE;             \
        (x).name[0]       = '\0';                      \
    } while (0)

#ifdef __cplusplus
}
#endif

#endif  /* PS3TC_SYS_EVENT_H */
