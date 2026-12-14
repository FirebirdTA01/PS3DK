/* sys/ioctl.h - ioctl for sockets (implemented in libnet).
 *
 * Requests (BSD encodings):
 *   FIONBIO        int *: nonzero makes the socket non-blocking (lv2's SO_NBIO), zero blocking again.
 *   FIONREAD       int *: bytes that a recv would return now without blocking, at most 65536 (it is
 *                  measured with a non-blocking MSG_PEEK into a 64 KiB scratch buffer).
 *   SIOCGIFCONF    struct ifconf *: one struct ifreq per interface with its IPv4 address.
 *   SIOCGIFADDR, SIOCGIFNETMASK, SIOCGIFBRDADDR, SIOCGIFFLAGS, SIOCGIFMTU
 *                  struct ifreq * with ifr_name set: that interface's value.
 * fd must be a socket.  Other descriptors fail with ENOTTY, unknown requests with ENOTTY, an unknown
 * interface name with ENXIO.  The interface requests need netctl (see net/if.h).
 * See docs/sdk/posix-net-if.md. */
#ifndef __PS3DK_SYS_IOCTL_H__
#define __PS3DK_SYS_IOCTL_H__

#ifdef __SPU__
#error "sys/ioctl.h is PPU-only"
#endif

#include <net/if.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IOCPARM_MASK 0x1fff
#define IOC_VOID     0x20000000UL
#define IOC_OUT      0x40000000UL
#define IOC_IN       0x80000000UL
#define IOC_INOUT    (IOC_IN | IOC_OUT)

#define _IOC(inout, group, num, len) \
	((unsigned long)((inout) | (((unsigned long)(len) & IOCPARM_MASK) << 16) | ((group) << 8) | (num)))
#define _IO(g, n)        _IOC(IOC_VOID, (g), (n), 0)
#define _IOR(g, n, t)    _IOC(IOC_OUT, (g), (n), sizeof(t))
#define _IOW(g, n, t)    _IOC(IOC_IN, (g), (n), sizeof(t))
#define _IOWR(g, n, t)   _IOC(IOC_INOUT, (g), (n), sizeof(t))

#define FIONREAD        _IOR('f', 127, int)
#define FIONBIO         _IOW('f', 126, int)

#define SIOCGIFFLAGS    _IOWR('i', 17, struct ifreq)
#define SIOCGIFADDR     _IOWR('i', 33, struct ifreq)
#define SIOCGIFBRDADDR  _IOWR('i', 35, struct ifreq)
#define SIOCGIFCONF     _IOWR('i', 36, struct ifconf)
#define SIOCGIFNETMASK  _IOWR('i', 37, struct ifreq)
#define SIOCGIFMTU      _IOWR('i', 51, struct ifreq)

int ioctl(int fd, unsigned long request, ...);

#ifdef __cplusplus
}
#endif

#endif
