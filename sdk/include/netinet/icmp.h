/*! \file netinet/icmp.h
 \brief ICMP header layout, message types and codes.

 The 4 bytes after the checksum depend on the type: an echo identifier and
 sequence (`h.icmp_id`, `h.icmp_seq`), a redirect gateway (`h.un.icmp_gwaddr`
 - note the `un.`, unlike the others), or the next-hop MTU of a
 fragmentation-needed message (`h.icmp_unused`, `h.icmp_nextmtu`); all three
 overlay one union, `un`.
*/
#ifndef __PS3DK_NETINET_ICMP_H__
#define __PS3DK_NETINET_ICMP_H__

#include <netinet/in.h>

typedef struct icmp_hdr {
	unsigned char  icmp_type;
	unsigned char  icmp_code;
	unsigned short icmp_cksum;
	union {
		struct echo {
			unsigned short id;
			unsigned short sequence;
		} echo;
		unsigned int gateway;
		struct frag {
			unsigned short unused;
			unsigned short mtu;
		} frag;
	} un;
} ICMP_HDR;

#define icmp_id      un.echo.id
#define icmp_seq     un.echo.sequence
#define icmp_gwaddr  gateway
#define icmp_unused  un.frag.unused
#define icmp_nextmtu un.frag.mtu

/* Message types. */
#define ICMP_TYPE_ECHO_REPLY           0
#define ICMP_TYPE_DEST_UNREACH         3
#define ICMP_TYPE_SOURCE_QUENCH        4
#define ICMP_TYPE_REDIRECT             5
#define ICMP_TYPE_ECHO_REQUEST         8
#define ICMP_TYPE_TIME_EXCEEDED        11
#define ICMP_TYPE_PARAMETER_PROBLEM    12
#define ICMP_TYPE_TIMESTAMP_REQUEST    13
#define ICMP_TYPE_TIMESTAMP_REPLY      14
#define ICMP_TYPE_INFORMATION_REQUEST  15
#define ICMP_TYPE_INFORMATION_REPLY    16
#define ICMP_TYPE_ADDRESS_MASK_REQUEST 17
#define ICMP_TYPE_ADDRESS_MASK_REPLY   18

/* Destination-unreachable codes. */
#define ICMP_CODE_NET_UNREACH          0
#define ICMP_CODE_HOST_UNREACH         1
#define ICMP_CODE_PROTO_UNREACH        2
#define ICMP_CODE_PORT_UNREACH         3
#define ICMP_CODE_FRAG_AND_DF          4
#define ICMP_CODE_SRC_HOST_FAILED      5
#define ICMP_CODE_DST_NET_UNKNOWN      6
#define ICMP_CODE_DST_HOST_UNKNOWN     7
#define ICMP_CODE_SRC_HOST_ISOLATED    8
#define ICMP_CODE_NET_ADMIN_PROHIBITED 9
#define ICMP_CODE_NET_HOST_PROHIBITED  10
#define ICMP_CODE_NET_TOS              11
#define ICMP_CODE_HOST_TOS             12

/* Time-exceeded codes. */
#define ICMP_CODE_TTL_EXCEEDED         0
#define ICMP_CODE_FRT_EXCEEDED         1   /* fragment reassembly time */

#endif /* __PS3DK_NETINET_ICMP_H__ */
