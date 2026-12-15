/*! \file netinet/tcp.h
 \brief TCP-level socket options.
*/
#ifndef __PS3DK_NETINET_TCP_H__
#define __PS3DK_NETINET_TCP_H__

#include <netinet/in.h>

#ifndef TCP_NODELAY
#define TCP_NODELAY          0x01
#endif
#ifndef TCP_MAXSEG
#define TCP_MAXSEG           0x02
#endif
#ifndef TCP_MSS_TO_ADVERTISE
#define TCP_MSS_TO_ADVERTISE 0x03
#endif

#endif /* __PS3DK_NETINET_TCP_H__ */
