/* net/if.h - network interface names, flags and the ifreq/ifconf records (implemented in libnet).
 *
 * The console has two interfaces: "lo0" (index 1, loopback) and its network device, "eth0" when the
 * system is set up for a wired connection or "wlan0" for a wireless one (index 2).  The device's
 * state and address come from netctl, so the application must have loaded the NETCTL module and
 * called cellNetCtlInit (link -lnetctl_stub).  See docs/sdk/posix-net-if.md. */
#ifndef __PS3DK_NET_IF_H__
#define __PS3DK_NET_IF_H__

#ifdef __SPU__
#error "net/if.h is PPU-only"
#endif

#include <stdint.h>
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IF_NAMESIZE 16
#define IFNAMSIZ    IF_NAMESIZE

/* interface flags (ifr_flags, ifa_flags) */
#define IFF_UP          0x1
#define IFF_BROADCAST   0x2
#define IFF_LOOPBACK    0x8
#define IFF_RUNNING     0x40
#define IFF_MULTICAST   0x8000

struct if_nameindex {
	unsigned int if_index;
	char *if_name;
};

unsigned int if_nametoindex(const char *ifname);
char *if_indextoname(unsigned int ifindex, char *ifname);
struct if_nameindex *if_nameindex(void);
void if_freenameindex(struct if_nameindex *ptr);

/* one interface, for the SIOCGIF* requests of ioctl (sys/ioctl.h) */
struct ifreq {
	char ifr_name[IFNAMSIZ];
	union {
		struct sockaddr ifru_addr;
		struct sockaddr ifru_netmask;
		struct sockaddr ifru_broadaddr;
		short ifru_flags;
		int ifru_mtu;
		int ifru_index;
	} ifr_ifru;
};
#define ifr_addr      ifr_ifru.ifru_addr
#define ifr_netmask   ifr_ifru.ifru_netmask
#define ifr_broadaddr ifr_ifru.ifru_broadaddr
#define ifr_flags     ifr_ifru.ifru_flags
#define ifr_mtu       ifr_ifru.ifru_mtu
#define ifr_index     ifr_ifru.ifru_index

/* the interface list of SIOCGIFCONF: the caller supplies the buffer and its size in ifc_len */
struct ifconf {
	int ifc_len;
	union {
		char *ifcu_buf;
		struct ifreq *ifcu_req;
	} ifc_ifcu;
};
#define ifc_buf ifc_ifcu.ifcu_buf
#define ifc_req ifc_ifcu.ifcu_req

#ifdef __cplusplus
}
#endif

#endif
