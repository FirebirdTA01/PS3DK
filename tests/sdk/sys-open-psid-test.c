/*
 * sys-open-psid-test.c - <sys/ss_get_open_psid.h>: the open-PSID record is
 * two big-endian 64-bit words in both PPU data models, and the wrapper
 * issues syscall 872.  Compiled by sys-open-psid-test.sh: the asserts are
 * compile-time checks; call_psid is disassembled to find the number.
 */
#include <stddef.h>
#include <sys/ss_get_open_psid.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

LAYOUT_ASSERT(sizeof(CellSsOpenPSID) == 16, "CellSsOpenPSID size");
LAYOUT_ASSERT(offsetof(CellSsOpenPSID, high) == 0, "CellSsOpenPSID.high offset");
LAYOUT_ASSERT(offsetof(CellSsOpenPSID, low) == 8, "CellSsOpenPSID.low offset");

#ifdef __cplusplus
extern "C" {
#endif
int call_psid(CellSsOpenPSID *p) { return sys_ss_get_open_psid(p); }
#ifdef __cplusplus
}
#endif
