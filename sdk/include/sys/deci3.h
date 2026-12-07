/*
 * PS3 Custom Toolchain - sys/deci3.h
 *
 * Target-side DECI3 (Debug Communication Interface v3) session system calls
 * (LV2 syscalls 880-884) for host<->target protocol drivers on development
 * hardware (Reference Tool / Debugging Station).  On retail consoles or
 * environments without a DECI3 manager, the kernel returns ENOSYS (0x80010003)
 * or SYS_DECI3_ENXIO (0x8051020b).
 *
 * Clean-room declaration from the DECI3 Reference and Overview documentation
 * (signatures, types, error codes) and public LV2 syscall numbering (880-884).
 */

#ifndef PS3TC_SYS_DECI3_H
#define PS3TC_SYS_DECI3_H

#include <stddef.h>
#include <stdint.h>
#include <cell/error.h>         /* CELL_OK */
#include <ppu-types.h>          /* sys_event_queue_t */
#include <sys/lv2_syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LV2 syscall numbers. */
#define SYS_DECI3_OPEN              880
#define SYS_DECI3_CREATE_EVENT_PATH 881
#define SYS_DECI3_CLOSE             882
#define SYS_DECI3_SEND              883
#define SYS_DECI3_RECEIVE           884

/* Documented DECI3 types (DECI3 Overview: 32-bit protocol number). */
typedef uint32_t sys_deci3_protocol_t;
typedef uint32_t sys_deci3_port_t;
typedef uint32_t sys_deci3_session_t;

/* Documented DECI3 return codes (libdeci3 Reference). */
#define SYS_DECI3_OK                0
#define SYS_DECI3_EINVAL            ((int)0x80510201)
#define SYS_DECI3_EBADF             ((int)0x80510202)
#define SYS_DECI3_EALREADYUSE       ((int)0x80510203)
#define SYS_DECI3_EMFILE            ((int)0x80510204)
#define SYS_DECI3_EPKTSIZE          ((int)0x80510205)
#define SYS_DECI3_ENOHOSTIF         ((int)0x80510206)
#define SYS_DECI3_ENOSPACE          ((int)0x80510207)
#define SYS_DECI3_EPERM             ((int)0x80510208)
#define SYS_DECI3_ENOMEM            ((int)0x80510209)
#define SYS_DECI3_EBUSY             ((int)0x8051020a)
#define SYS_DECI3_ENXIO             ((int)0x8051020b)
#define SYS_DECI3_EFAULT            ((int)0x8051020c)

/* Documented event types reported in sys_event_t.data1 (libdeci3 Reference
 * defines these macro names without publishing numeric values). */
#define SYS_DECI3_EVENT_COMM_ENABLED    1U
#define SYS_DECI3_EVENT_COMM_DISABLED   2U
#define SYS_DECI3_EVENT_DATA_READY      3U
#define SYS_DECI3_EVENT_TX_FAILED       4U

/* Documented sizing macros (libdeci3 Reference / DECI3 Overview: max packet
 * 64 KiB - 1 minus 16-byte DECI3 header; exact default values are omitted in
 * the reference tables). */
#define SYS_DECI3_DEFAULT_BUFFER_SIZE   0x10000U
#define SYS_DECI3_DEFAULT_QUEUE_SIZE    16U
#define SYS_DECI3_MAX_PAYLOAD_LENGTH    (0xFFFFU - 0x10U)

/* Create a new DECI3 session for (protocol, port); stores handle in *session_id. */
LV2_SYSCALL sys_deci3_open(sys_deci3_protocol_t protocol,
                           sys_deci3_port_t port,
                           void *option,
                           sys_deci3_session_t *session_id)
{
    lv2syscall4(SYS_DECI3_OPEN,
                (u64)protocol,
                (u64)port,
                (u64)(uintptr_t)option,
                (u64)(uintptr_t)session_id);
    return_to_user_prog(s32);
}

/* Attach an event queue and receive buffer size to enable host communication. */
LV2_SYSCALL sys_deci3_create_event_path(sys_deci3_session_t session_id,
                                        size_t bufsize,
                                        sys_event_queue_t event_queue_id)
{
    lv2syscall3(SYS_DECI3_CREATE_EVENT_PATH,
                (u64)session_id,
                (u64)bufsize,
                (u64)event_queue_id);
    return_to_user_prog(s32);
}

/* Close a DECI3 session opened with sys_deci3_open(). */
LV2_SYSCALL sys_deci3_close(sys_deci3_session_t session_id)
{
    lv2syscall1(SYS_DECI3_CLOSE, (u64)session_id);
    return_to_user_prog(s32);
}

/* Send one DECI3 packet (up to SYS_DECI3_MAX_PAYLOAD_LENGTH bytes). */
LV2_SYSCALL sys_deci3_send(sys_deci3_session_t session_id,
                           uint8_t *buf,
                           size_t size)
{
    lv2syscall3(SYS_DECI3_SEND,
                (u64)session_id,
                (u64)(uintptr_t)buf,
                (u64)size);
    return_to_user_prog(s32);
}

/* Receive one DECI3 packet into buf[0..size). */
LV2_SYSCALL sys_deci3_receive(sys_deci3_session_t session_id,
                              uint8_t *buf,
                              size_t size)
{
    lv2syscall3(SYS_DECI3_RECEIVE,
                (u64)session_id,
                (u64)(uintptr_t)buf,
                (u64)size);
    return_to_user_prog(s32);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_SYS_DECI3_H */
