/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * netif.c - interface names, getifaddrs and ioctl for sockets (net/if.h, ifaddrs.h, sys/ioctl.h).
 *
 * The console has two interfaces: lo0 (index 1) and its network device (index 2), named eth0 or
 * wlan0 after netctl's CELL_NET_CTL_INFO_DEVICE.  Everything about the device (name, link, MTU,
 * address, netmask) comes from netctl, so the application must have initialised it (cellNetCtlInit);
 * when netctl does not answer, only lo0 exists.  ioctl serves FIONBIO and FIONREAD on sockets and the
 * SIOCGIF* interface queries.  See docs/sdk/posix-net-if.md.
 */
#include <cell/libnetctl.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#define LO_NAME  "lo0"
#define LO_INDEX 1u
#define DEV_INDEX 2u
#define LO_MTU   16384

/* One interface as this module sees it. */
typedef struct {
	const char *name;
	unsigned int index;
	unsigned int flags;
	int mtu;
	int has_addr;
	uint32_t addr, mask;   /* host byte order */
} netif;

/* "a.b.c.d" -> host-order address; 0 on success */
static int parse_quad(const char *s, uint32_t *out)
{
	uint32_t v = 0;
	for (int part = 0; part < 4; part++) {
		unsigned n = 0, digits = 0;
		while (*s >= '0' && *s <= '9' && digits < 4) { n = n * 10u + (unsigned)(*s++ - '0'); digits++; }
		if (!digits || n > 255) return -1;
		v = (v << 8) | n;
		if (part < 3) { if (*s++ != '.') return -1; }
	}
	if (*s) return -1;
	*out = v;
	return 0;
}

static void loopback(netif *i)
{
	memset(i, 0, sizeof *i);
	i->name = LO_NAME;
	i->index = LO_INDEX;
	i->flags = IFF_UP | IFF_LOOPBACK | IFF_RUNNING | IFF_MULTICAST;
	i->mtu = LO_MTU;
	i->has_addr = 1;
	i->addr = 0x7f000001u;
	i->mask = 0xff000000u;
}

/* The network device from netctl; 0 when netctl answers, -1 when it does not (not initialised). */
static int device(netif *i)
{
	union CellNetCtlInfo info;
	int state = 0;
	memset(i, 0, sizeof *i);
	if (cellNetCtlGetState(&state) != 0) return -1;   /* netctl not initialised */
	memset(&info, 0, sizeof info);
	/* with the network off netctl may not report the device: it is then the wired one, not running */
	const int known = cellNetCtlGetInfo(CELL_NET_CTL_INFO_DEVICE, &info) == 0;
	i->name = known && info.device == CELL_NET_CTL_DEVICE_WIRELESS ? "wlan0" : "eth0";
	i->index = DEV_INDEX;
	i->flags = IFF_UP | IFF_BROADCAST | IFF_MULTICAST;
	memset(&info, 0, sizeof info);
	if (cellNetCtlGetInfo(CELL_NET_CTL_INFO_LINK, &info) == 0 && info.link == CELL_NET_CTL_LINK_CONNECTED)
		i->flags |= IFF_RUNNING;
	memset(&info, 0, sizeof info);
	i->mtu = cellNetCtlGetInfo(CELL_NET_CTL_INFO_MTU, &info) == 0 ? (int)info.mtu : 1500;
	if (state == CELL_NET_CTL_STATE_IPObtained) {
		union CellNetCtlInfo a, m;
		memset(&a, 0, sizeof a);
		memset(&m, 0, sizeof m);
		if (cellNetCtlGetInfo(CELL_NET_CTL_INFO_IP_ADDRESS, &a) == 0 &&
		    cellNetCtlGetInfo(CELL_NET_CTL_INFO_NETMASK, &m) == 0 &&
		    parse_quad(a.ip_address, &i->addr) == 0 && parse_quad(m.netmask, &i->mask) == 0)
			i->has_addr = 1;
	}
	return 0;
}

/* The interfaces: lo0, then the device when netctl answers.  Returns how many (1 or 2). */
static int interfaces(netif out[2], int *netctl_ok)
{
	loopback(&out[0]);
	const int ok = device(&out[1]) == 0;
	if (netctl_ok) *netctl_ok = ok;
	return ok ? 2 : 1;
}

static void set_sin(struct sockaddr *sa, uint32_t host_addr)
{
	struct sockaddr_in *sin = (struct sockaddr_in *)sa;
	memset(sin, 0, sizeof *sin);
	sin->sin_len = (uint8_t)sizeof *sin;
	sin->sin_family = AF_INET;
	sin->sin_addr.s_addr = htonl(host_addr);
}

/* ---- if_nametoindex and friends ---- */

unsigned int if_nametoindex(const char *ifname)
{
	netif n[2];
	const int count = interfaces(n, NULL);
	for (int k = 0; ifname && k < count; k++)
		if (!strcmp(ifname, n[k].name)) return n[k].index;
	errno = ENXIO;
	return 0;
}

char *if_indextoname(unsigned int ifindex, char *ifname)
{
	netif n[2];
	const int count = interfaces(n, NULL);
	for (int k = 0; ifname && k < count; k++)
		if (n[k].index == ifindex) {
			strncpy(ifname, n[k].name, IF_NAMESIZE - 1);
			ifname[IF_NAMESIZE - 1] = 0;
			return ifname;
		}
	errno = ENXIO;
	return NULL;
}

struct if_nameindex *if_nameindex(void)
{
	netif n[2];
	const int count = interfaces(n, NULL);
	/* one block: the array (with its terminating zero entry), then the names */
	struct if_nameindex *r = calloc(1, sizeof(struct if_nameindex) * 3 + IF_NAMESIZE * 2);
	if (!r) { errno = ENOBUFS; return NULL; }
	char *names = (char *)(r + 3);
	for (int k = 0; k < count; k++) {
		r[k].if_index = n[k].index;
		r[k].if_name = names + k * IF_NAMESIZE;
		strncpy(r[k].if_name, n[k].name, IF_NAMESIZE - 1);
	}
	return r;
}

void if_freenameindex(struct if_nameindex *ptr) { free(ptr); }

/* ---- getifaddrs ---- */

typedef struct {
	struct ifaddrs ifa;
	struct sockaddr_in addr, mask, brd;
	char name[IF_NAMESIZE];
} ifa_block;

int getifaddrs(struct ifaddrs **ifap)
{
	netif n[2];
	int netctl_ok = 0;
	if (!ifap) { errno = EINVAL; return -1; }
	const int count = interfaces(n, &netctl_ok);
	if (!netctl_ok) { errno = ENETDOWN; return -1; }   /* netctl not initialised: the device is unknown */
	struct ifaddrs *head = NULL, **tail = &head;
	for (int k = 0; k < count; k++) {
		ifa_block *b = calloc(1, sizeof *b);
		if (!b) { freeifaddrs(head); errno = ENOBUFS; return -1; }
		strncpy(b->name, n[k].name, IF_NAMESIZE - 1);
		b->ifa.ifa_name = b->name;
		b->ifa.ifa_flags = n[k].flags;
		if (n[k].has_addr) {
			set_sin((struct sockaddr *)&b->addr, n[k].addr);
			set_sin((struct sockaddr *)&b->mask, n[k].mask);
			b->ifa.ifa_addr = (struct sockaddr *)&b->addr;
			b->ifa.ifa_netmask = (struct sockaddr *)&b->mask;
			if (n[k].flags & IFF_BROADCAST) {
				set_sin((struct sockaddr *)&b->brd, n[k].addr | ~n[k].mask);
				b->ifa.ifa_broadaddr = (struct sockaddr *)&b->brd;
			}
		}
		*tail = &b->ifa;
		tail = &b->ifa.ifa_next;
	}
	*ifap = head;
	return 0;
}

void freeifaddrs(struct ifaddrs *ifa)
{
	while (ifa) {
		struct ifaddrs *next = ifa->ifa_next;
		free(ifa);   /* the ifaddrs record is the head of its block */
		ifa = next;
	}
}

/* ---- ioctl ---- */

/* librt tags socket descriptors with SOCKET_FD_MASK; anything else is a file or a console. */
static int is_socket(int fd) { return fd >= 0 && (fd & SOCKET_FD_MASK); }

static int if_query(unsigned long request, struct ifreq *r)
{
	netif n[2];
	const int count = interfaces(n, NULL);
	const netif *i = NULL;
	if (!r) { errno = EFAULT; return -1; }
	for (int k = 0; k < count; k++)
		if (!strncmp(r->ifr_name, n[k].name, IFNAMSIZ)) i = &n[k];
	if (!i) { errno = ENXIO; return -1; }
	if (request == SIOCGIFFLAGS) { r->ifr_flags = (short)i->flags; return 0; }
	if (request == SIOCGIFMTU) { r->ifr_mtu = i->mtu; return 0; }
	if (!i->has_addr) { errno = EADDRNOTAVAIL; return -1; }
	if (request == SIOCGIFADDR) set_sin(&r->ifr_addr, i->addr);
	else if (request == SIOCGIFNETMASK) set_sin(&r->ifr_netmask, i->mask);
	else if (request == SIOCGIFBRDADDR) {
		if (!(i->flags & IFF_BROADCAST)) { errno = EINVAL; return -1; }
		set_sin(&r->ifr_broadaddr, i->addr | ~i->mask);
	}
	return 0;
}

static int if_conf(struct ifconf *c)
{
	netif n[2];
	if (!c || c->ifc_len < 0) { errno = EFAULT; return -1; }
	const int count = interfaces(n, NULL);
	int used = 0;
	for (int k = 0; k < count; k++) {
		if (!n[k].has_addr) continue;
		if (c->ifc_buf) {
			if (c->ifc_len - used < (int)sizeof(struct ifreq)) break;
			struct ifreq *r = (struct ifreq *)(c->ifc_buf + used);
			memset(r, 0, sizeof *r);
			strncpy(r->ifr_name, n[k].name, IFNAMSIZ - 1);
			set_sin(&r->ifr_addr, n[k].addr);
		}
		used += (int)sizeof(struct ifreq);
	}
	c->ifc_len = used;   /* with no buffer: the size a full list needs */
	return 0;
}

int ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	va_start(ap, request);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (!is_socket(fd)) { errno = ENOTTY; return -1; }
	if (request == FIONBIO) {
		if (!arg) { errno = EFAULT; return -1; }
		int on = *(int *)arg != 0;
		return setsockopt(fd, SOL_SOCKET, SO_NBIO, &on, sizeof on);
	}
	if (request == FIONREAD) {
		static char scratch[65536];   /* MSG_PEEK target; the bytes stay queued */
		if (!arg) { errno = EFAULT; return -1; }
		const int saved = errno;
		ssize_t n = recv(fd, scratch, sizeof scratch, MSG_PEEK | MSG_DONTWAIT);
		if (n < 0) {
			if (errno != EWOULDBLOCK && errno != EAGAIN) return -1;
			errno = saved;
			n = 0;
		}
		*(int *)arg = (int)n;
		return 0;
	}
	if (request == SIOCGIFCONF) return if_conf((struct ifconf *)arg);
	if (request == SIOCGIFADDR || request == SIOCGIFNETMASK || request == SIOCGIFBRDADDR ||
	    request == SIOCGIFFLAGS || request == SIOCGIFMTU)
		return if_query(request, (struct ifreq *)arg);
	errno = ENOTTY;
	return -1;
}
