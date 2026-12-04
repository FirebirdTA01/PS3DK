/*
 * netinet-headers-test.c - <netinet/ip.h>, <netinet/icmp.h>, <netinet/tcp.h>.
 *
 * Compiled (not run) by netinet-headers-test.sh in C and C++, ILP32 and
 * LP64: the IPv4 and ICMP header layouts are the wire layouts (20 and 8
 * bytes, every field at its protocol offset), the accessor macros reach the
 * union members, and the flag/type/code values are the protocol's.
 * ip_ver_hl_45() must compile to "return 0x45": the version is the HIGH
 * nibble of the first byte on this big-endian target (the script checks the
 * assembly).
 */
#include <stddef.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/icmp.h>
#include <netinet/tcp.h>

#if defined(__cplusplus)
#define CHECK(cond, msg) static_assert(cond, msg)
#else
#define CHECK(cond, msg) _Static_assert(cond, msg)
#endif

CHECK(sizeof(IP_HDR) == 20, "IP_HDR size");
CHECK(offsetof(IP_HDR, ip_tos) == 1 && offsetof(IP_HDR, ip_len) == 2, "IP_HDR tos/len");
CHECK(offsetof(IP_HDR, ip_id) == 4 && offsetof(IP_HDR, ip_off) == 6, "IP_HDR id/off");
CHECK(offsetof(IP_HDR, ip_ttl) == 8 && offsetof(IP_HDR, ip_p) == 9, "IP_HDR ttl/p");
CHECK(offsetof(IP_HDR, ip_sum) == 10, "IP_HDR sum");
CHECK(offsetof(IP_HDR, ip_src) == 12 && offsetof(IP_HDR, ip_dst) == 16, "IP_HDR src/dst");
CHECK(offsetof(IP_HDR, opts) == 20, "IP_HDR options follow the fixed header");
CHECK(sizeof(((IP_HDR *)0)->un) == 1, "IP_HDR version/length byte");

CHECK(sizeof(ICMP_HDR) == 8, "ICMP_HDR size");
CHECK(offsetof(ICMP_HDR, icmp_code) == 1 && offsetof(ICMP_HDR, icmp_cksum) == 2, "ICMP_HDR code/cksum");
CHECK(offsetof(ICMP_HDR, icmp_id) == 4 && offsetof(ICMP_HDR, icmp_seq) == 6, "ICMP_HDR echo id/seq");
CHECK(offsetof(ICMP_HDR, un.icmp_gwaddr) == 4, "ICMP_HDR gateway");
CHECK(offsetof(ICMP_HDR, icmp_unused) == 4 && offsetof(ICMP_HDR, icmp_nextmtu) == 6, "ICMP_HDR frag unused/mtu");

CHECK(IPVERSION == 4 && IP_RF == 0x8000 && IP_DF == 0x4000 && IP_MF == 0x2000, "IP flags");
CHECK(IP_OFFMASK == 0x1fff && IP_MAXPACKET == 65535, "IP offset mask / max packet");
CHECK(ICMP_TYPE_ECHO_REPLY == 0 && ICMP_TYPE_DEST_UNREACH == 3 && ICMP_TYPE_ECHO_REQUEST == 8, "ICMP echo/unreach types");
CHECK(ICMP_TYPE_TIME_EXCEEDED == 11 && ICMP_TYPE_ADDRESS_MASK_REPLY == 18, "ICMP time-exceeded / mask-reply types");
CHECK(ICMP_CODE_PORT_UNREACH == 3 && ICMP_CODE_FRAG_AND_DF == 4 && ICMP_CODE_HOST_TOS == 12, "ICMP unreachable codes");
CHECK(ICMP_CODE_TTL_EXCEEDED == 0 && ICMP_CODE_FRT_EXCEEDED == 1, "ICMP time-exceeded codes");

#ifdef __cplusplus
extern "C" {
#endif
unsigned ip_ver_hl_45(void)
{
	IP_HDR h;
	h.un.ver_hl = 0;
	h.ip_v = 4;
	h.ip_hl = 5;
	return h.un.ver_hl;
}

unsigned ip_get_set(void)
{
	IP_HDR h;
	ip_set_ver_hl(&h.un, 4, 6);
	return ip_get_ver(&h.un) * 16u + ip_get_hl(&h.un) + h.ip_v * 0u;
}

unsigned icmp_fields(ICMP_HDR *p)
{
	p->icmp_id = 1;
	p->icmp_seq = 2;
	return p->un.icmp_gwaddr + p->icmp_unused + p->icmp_nextmtu;
}
#ifdef __cplusplus
}
#endif
