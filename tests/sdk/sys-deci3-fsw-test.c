/*
 * sys-deci3-fsw-test.c - compile-time and syscall-number checks for
 * <sys/deci3.h> (syscalls 880-884) and <sys/fsw.h> (syscalls 633-634).
 *
 * Compiled by sys-deci3-fsw-test.sh in C (gnu99, c11) and C++ (c++17) for both
 * ILP32 and LP64 with -O2 -Wall -Wextra -Werror.  The seven call_* functions
 * are disassembled to confirm each wrapper loads the expected syscall number
 * into r11 before `sc`.
 */
#include <sys/deci3.h>
#include <sys/fsw.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

/* LV2 syscall numbers */
CHECK(SYS_DECI3_OPEN == 880 &&
      SYS_DECI3_CREATE_EVENT_PATH == 881 &&
      SYS_DECI3_CLOSE == 882 &&
      SYS_DECI3_SEND == 883 &&
      SYS_DECI3_RECEIVE == 884,
      "DECI3 syscall numbers");
CHECK(SYS_FSW_CONNECT_EVENT == 633 &&
      SYS_FSW_DISCONNECT_EVENT == 634,
      "FSW syscall numbers");

/* Documented DECI3 types */
CHECK(sizeof(sys_deci3_protocol_t) == 4, "sys_deci3_protocol_t is 32-bit");
CHECK(sizeof(sys_deci3_port_t) == 4, "sys_deci3_port_t is 32-bit");
CHECK(sizeof(sys_deci3_session_t) == 4, "sys_deci3_session_t is 32-bit");

/* Documented DECI3 error codes */
CHECK(SYS_DECI3_OK == 0, "SYS_DECI3_OK");
CHECK(SYS_DECI3_EINVAL == (int)0x80510201, "SYS_DECI3_EINVAL");
CHECK(SYS_DECI3_EBADF == (int)0x80510202, "SYS_DECI3_EBADF");
CHECK(SYS_DECI3_EALREADYUSE == (int)0x80510203, "SYS_DECI3_EALREADYUSE");
CHECK(SYS_DECI3_EMFILE == (int)0x80510204, "SYS_DECI3_EMFILE");
CHECK(SYS_DECI3_EPKTSIZE == (int)0x80510205, "SYS_DECI3_EPKTSIZE");
CHECK(SYS_DECI3_ENOHOSTIF == (int)0x80510206, "SYS_DECI3_ENOHOSTIF");
CHECK(SYS_DECI3_ENOSPACE == (int)0x80510207, "SYS_DECI3_ENOSPACE");
CHECK(SYS_DECI3_EPERM == (int)0x80510208, "SYS_DECI3_EPERM");
CHECK(SYS_DECI3_ENOMEM == (int)0x80510209, "SYS_DECI3_ENOMEM");
CHECK(SYS_DECI3_EBUSY == (int)0x8051020a, "SYS_DECI3_EBUSY");
CHECK(SYS_DECI3_ENXIO == (int)0x8051020b, "SYS_DECI3_ENXIO");
CHECK(SYS_DECI3_EFAULT == (int)0x8051020c, "SYS_DECI3_EFAULT");

/* Documented DECI3 event and sizing constants */
CHECK(SYS_DECI3_EVENT_COMM_ENABLED != SYS_DECI3_EVENT_COMM_DISABLED &&
      SYS_DECI3_EVENT_COMM_ENABLED != SYS_DECI3_EVENT_DATA_READY &&
      SYS_DECI3_EVENT_COMM_ENABLED != SYS_DECI3_EVENT_TX_FAILED &&
      SYS_DECI3_EVENT_COMM_DISABLED != SYS_DECI3_EVENT_DATA_READY &&
      SYS_DECI3_EVENT_COMM_DISABLED != SYS_DECI3_EVENT_TX_FAILED &&
      SYS_DECI3_EVENT_DATA_READY != SYS_DECI3_EVENT_TX_FAILED,
      "DECI3 event constants are distinct");
CHECK(SYS_DECI3_DEFAULT_BUFFER_SIZE > 0, "SYS_DECI3_DEFAULT_BUFFER_SIZE");
CHECK(SYS_DECI3_DEFAULT_QUEUE_SIZE > 0, "SYS_DECI3_DEFAULT_QUEUE_SIZE");
CHECK(SYS_DECI3_MAX_PAYLOAD_LENGTH == (0xFFFFU - 0x10U),
      "SYS_DECI3_MAX_PAYLOAD_LENGTH");

/* FSW event key and preserved <cell/cell_fs.h> re-export */
CHECK(sizeof(SYS_FSW_EVENT_KEY) == 8, "SYS_FSW_EVENT_KEY is 64-bit");
CHECK(CELL_FS_SUCCEEDED == 0, "<sys/fsw.h> preserves <cell/cell_fs.h>");

#ifdef __cplusplus
extern "C" {
#endif

int call_deci3_open(sys_deci3_protocol_t proto, sys_deci3_port_t port,
                    void *opt, sys_deci3_session_t *sid)
{
    return sys_deci3_open(proto, port, opt, sid);
}

int call_deci3_create_event_path(sys_deci3_session_t sid, size_t bufsize,
                                 sys_event_queue_t eq)
{
    return sys_deci3_create_event_path(sid, bufsize, eq);
}

int call_deci3_close(sys_deci3_session_t sid)
{
    return sys_deci3_close(sid);
}

int call_deci3_send(sys_deci3_session_t sid, uint8_t *buf, size_t size)
{
    return sys_deci3_send(sid, buf, size);
}

int call_deci3_receive(sys_deci3_session_t sid, uint8_t *buf, size_t size)
{
    return sys_deci3_receive(sid, buf, size);
}

int call_fsw_connect(sys_event_queue_t eq)
{
    return sys_fsw_connect_event(eq);
}

int call_fsw_disconnect(void)
{
    return sys_fsw_disconnect_event();
}

/* Verify <cell/cell_fs.h> function declaration remains visible through <sys/fsw.h>. */
void *ref_cell_fs_open(void)
{
    return (void *)&cellFsOpen;
}

#ifdef __cplusplus
}
#endif
