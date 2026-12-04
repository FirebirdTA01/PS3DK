/*! \file netinet/ip.h
 \brief IPv4 header layout and flag values, for raw sockets
        (IPPROTO_RAW / IP_HDRINCL) and packet inspection.

 The version and header-length nibbles share one byte: `un.ver_hl` as a
 whole, or `ip_v` / `ip_hl` (the bitfields, version in the high nibble on
 this big-endian target).  ip_get_ver / ip_get_hl / ip_set_ver_hl take a
 pointer to anything with a `ver_hl` byte, such as `&hdr->un`.
*/
#ifndef __PS3DK_NETINET_IP_H__
#define __PS3DK_NETINET_IP_H__

#include <netinet/in.h>

typedef struct ip_hdr {
	union {
		struct ip_ver_hl {
			unsigned char ver:4;
			unsigned char hl:4;
		} ip_ver_hl;
		unsigned char ver_hl;
	} un;
	unsigned char  ip_tos;
	unsigned short ip_len;
	unsigned short ip_id;
	unsigned short ip_off;
	unsigned char  ip_ttl;
	unsigned char  ip_p;
	unsigned short ip_sum;
	struct in_addr ip_src;
	struct in_addr ip_dst;
	__extension__ unsigned char opts[0];
} IP_HDR;

#define ip_v  un.ip_ver_hl.ver
#define ip_hl un.ip_ver_hl.hl
#define ip_get_ver(p)            (((p)->ver_hl >> 4) & 0xf)
#define ip_get_hl(p)             (((p)->ver_hl >> 0) & 0xf)
#define ip_set_ver_hl(p, ver, hl) ((p)->ver_hl = (unsigned char)(((ver) << 4) | (hl)))

#define IPVERSION    4
#define IP_RF        0x8000   /* reserved fragment flag */
#define IP_DF        0x4000   /* don't fragment */
#define IP_MF        0x2000   /* more fragments */
#define IP_OFFMASK   0x1fff   /* fragment offset bits */
#define IP_MAXPACKET 65535

#endif /* __PS3DK_NETINET_IP_H__ */
