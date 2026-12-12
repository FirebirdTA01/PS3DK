/* ifaddrs.h - the interface address list (implemented in libnet, from netctl).
 *
 * getifaddrs lists "lo0" (127.0.0.1/8) and, once netctl reports an address, the network device
 * ("eth0" or "wlan0") with its IPv4 address, netmask and broadcast address.  The application must
 * have loaded the NETCTL module and called cellNetCtlInit (link -lnetctl_stub).  Free the list with
 * freeifaddrs.  See docs/sdk/posix-net-if.md. */
#ifndef __PS3DK_IFADDRS_H__
#define __PS3DK_IFADDRS_H__

#ifdef __SPU__
#error "ifaddrs.h is PPU-only"
#endif

#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ifaddrs {
	struct ifaddrs *ifa_next;
	char *ifa_name;
	unsigned int ifa_flags;      /* IFF_* from net/if.h */
	struct sockaddr *ifa_addr;
	struct sockaddr *ifa_netmask;
	struct sockaddr *ifa_dstaddr;
	void *ifa_data;
};
#define ifa_broadaddr ifa_dstaddr   /* broadcast address, on IFF_BROADCAST interfaces */

int getifaddrs(struct ifaddrs **ifap);
void freeifaddrs(struct ifaddrs *ifa);

#ifdef __cplusplus
}
#endif

#endif
