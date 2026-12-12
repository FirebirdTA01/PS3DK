/* hello-ppu-netif - network interfaces the POSIX way: net/if.h, ifaddrs.h and sys/ioctl.h.
 *
 * Lists the interfaces with getifaddrs and if_nameindex, queries them with the SIOCGIF* ioctls,
 * and checks that both agree with netctl.  Then FIONBIO and FIONREAD on a UDP socket that sends
 * a datagram to itself over the loopback interface.  Also the refusals: getifaddrs before netctl
 * is initialised (ENETDOWN), an unknown interface (ENXIO), ioctl on a descriptor that is not a
 * socket and an unknown request (ENOTTY).
 *
 * The sample starts the network and netctl but never finalizes the network: a run started by the
 * loader shares the loader hook's network, which must stay up, and process exit releases it.
 * Prints NETIF_OK, or NETIF_FAIL with the first problems. */
#include <arpa/inet.h>
#include <cell/libnet.h>
#include <cell/libnetctl.h>
#include <cell/sysmodule.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

static int failures;
#define EXPECT(cond, ...) do { if (!(cond)) { if (failures++ < 10) { printf("NETIF_FAIL "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static const char *addr_str(const struct sockaddr *sa, char *buf)
{
	if (!sa || sa->sa_family != AF_INET) return "-";
	const uint32_t a = ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr);
	sprintf(buf, "%u.%u.%u.%u", (unsigned)(a >> 24), (unsigned)(a >> 16) & 255u, (unsigned)(a >> 8) & 255u, (unsigned)a & 255u);
	return buf;
}

static uint32_t sin_addr_of(const struct sockaddr *sa)
{
	return sa && sa->sa_family == AF_INET ? ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr) : 0;
}

int main(void)
{
	printf("hello-ppu-netif: start\n");
	int net_mine = 0, netctl_mine = 0, netctl_mod = 0;
	if (cellSysmoduleLoadModule(CELL_SYSMODULE_NET) != 0) { printf("NETIF_FAIL load NET\n"); return 1; }
	int rc = sys_net_initialize_network();
	net_mine = rc == 0;
	printf("hello-ppu-netif: sys_net_initialize_network %d (%s)\n", rc, net_mine ? "started here" : "already up");

	/* before netctl: the device is unknown, so getifaddrs refuses and only lo0 is listed */
	netctl_mod = cellSysmoduleLoadModule(CELL_SYSMODULE_NETCTL) == 0;
	struct ifaddrs *list = NULL;
	int state = -1;
	const int netctl_was_up = cellNetCtlGetState(&state) == 0;
	if (!netctl_was_up) {
		errno = 0;
		EXPECT(getifaddrs(&list) == -1 && errno == ENETDOWN, "getifaddrs before cellNetCtlInit: errno %d", errno);
		struct if_nameindex *ni = if_nameindex();
		EXPECT(ni && ni[0].if_index == 1 && !strcmp(ni[0].if_name, "lo0") && ni[1].if_index == 0,
		       "if_nameindex before netctl lists only lo0");
		if_freenameindex(ni);
		rc = cellNetCtlInit();
		netctl_mine = rc == 0;
		EXPECT(rc == 0, "cellNetCtlInit %#x", (unsigned)rc);
	} else {
		printf("hello-ppu-netif: netctl already initialised (state %d), pre-init checks skipped\n", state);
	}

	union CellNetCtlInfo dev, ip;
	memset(&dev, 0, sizeof dev);
	memset(&ip, 0, sizeof ip);
	const int dev_known = cellNetCtlGetInfo(CELL_NET_CTL_INFO_DEVICE, &dev) == 0;
	if (!dev_known) printf("hello-ppu-netif: netctl does not report the device (network off?): eth0 assumed\n");
	cellNetCtlGetState(&state);
	const int has_ip = state == CELL_NET_CTL_STATE_IPObtained && cellNetCtlGetInfo(CELL_NET_CTL_INFO_IP_ADDRESS, &ip) == 0;
	const char *devname = dev.device == CELL_NET_CTL_DEVICE_WIRELESS ? "wlan0" : "eth0";
	printf("hello-ppu-netif: netctl state %d device %s ip %s\n", state, devname, has_ip ? ip.ip_address : "-");

	/* getifaddrs */
	EXPECT(getifaddrs(&list) == 0, "getifaddrs: errno %d", errno);
	int seen_lo = 0, seen_dev = 0;
	for (struct ifaddrs *i = list; i; i = i->ifa_next) {
		char a[16], m[16], b[16];
		printf("hello-ppu-netif: %-6s flags %#06x addr %s mask %s brd %s\n", i->ifa_name, i->ifa_flags,
		       addr_str(i->ifa_addr, a), addr_str(i->ifa_netmask, m), addr_str(i->ifa_broadaddr, b));
		if (!strcmp(i->ifa_name, "lo0")) {
			seen_lo = 1;
			EXPECT(sin_addr_of(i->ifa_addr) == 0x7f000001u && sin_addr_of(i->ifa_netmask) == 0xff000000u, "lo0 is 127.0.0.1/8");
			EXPECT((i->ifa_flags & (IFF_UP | IFF_LOOPBACK)) == (IFF_UP | IFF_LOOPBACK), "lo0 flags %#x", i->ifa_flags);
		} else if (!strcmp(i->ifa_name, devname)) {
			seen_dev = 1;
			if (has_ip) {
				EXPECT(i->ifa_addr && !strcmp(addr_str(i->ifa_addr, a), ip.ip_address), "%s address %s, netctl %s", devname,
				       addr_str(i->ifa_addr, a), ip.ip_address);
				const uint32_t ad = sin_addr_of(i->ifa_addr), mk = sin_addr_of(i->ifa_netmask);
				EXPECT(sin_addr_of(i->ifa_broadaddr) == (ad | ~mk), "%s broadcast is address | ~netmask", devname);
			}
		}
	}
	EXPECT(seen_lo && seen_dev, "getifaddrs lists lo0 (%d) and %s (%d)", seen_lo, devname, seen_dev);
	freeifaddrs(list);

	/* names and indexes */
	char name[IF_NAMESIZE];
	EXPECT(if_nametoindex("lo0") == 1 && if_nametoindex(devname) == 2, "if_nametoindex");
	errno = 0;
	EXPECT(if_nametoindex("ppp9") == 0 && errno == ENXIO, "if_nametoindex of an unknown name: errno %d", errno);
	EXPECT(if_indextoname(2, name) && !strcmp(name, devname), "if_indextoname(2)");

	/* the SIOCGIF* queries on a socket */
	const int s = socket(AF_INET, SOCK_DGRAM, 0);
	EXPECT(s >= 0, "socket: errno %d", errno);
	if (s >= 0) {
		struct ifreq r;
		memset(&r, 0, sizeof r);
		strcpy(r.ifr_name, "lo0");
		EXPECT(ioctl(s, SIOCGIFADDR, &r) == 0 && sin_addr_of(&r.ifr_addr) == 0x7f000001u, "SIOCGIFADDR lo0");
		EXPECT(ioctl(s, SIOCGIFFLAGS, &r) == 0 && (r.ifr_flags & IFF_LOOPBACK), "SIOCGIFFLAGS lo0");
		EXPECT(ioctl(s, SIOCGIFMTU, &r) == 0 && r.ifr_mtu == 16384, "SIOCGIFMTU lo0 (%d)", r.ifr_mtu);
		memset(&r, 0, sizeof r);
		strcpy(r.ifr_name, devname);
		EXPECT(ioctl(s, SIOCGIFMTU, &r) == 0 && r.ifr_mtu >= 576, "SIOCGIFMTU %s (%d)", devname, r.ifr_mtu);
		if (has_ip) {
			char a[16];
			EXPECT(ioctl(s, SIOCGIFADDR, &r) == 0 && !strcmp(addr_str(&r.ifr_addr, a), ip.ip_address), "SIOCGIFADDR %s", devname);
		}
		strcpy(r.ifr_name, "ppp9");
		errno = 0;
		EXPECT(ioctl(s, SIOCGIFADDR, &r) == -1 && errno == ENXIO, "SIOCGIFADDR unknown name: errno %d", errno);

		struct ifconf c;
		memset(&c, 0, sizeof c);
		EXPECT(ioctl(s, SIOCGIFCONF, &c) == 0, "SIOCGIFCONF size query");
		const int want = (has_ip ? 2 : 1) * (int)sizeof(struct ifreq);
		EXPECT(c.ifc_len == want, "SIOCGIFCONF needs %d bytes, expected %d", c.ifc_len, want);
		struct ifreq reqs[4];
		c.ifc_len = sizeof reqs;
		c.ifc_req = reqs;
		EXPECT(ioctl(s, SIOCGIFCONF, &c) == 0 && c.ifc_len == want && !strcmp(reqs[0].ifr_name, "lo0"), "SIOCGIFCONF list");

		/* FIONBIO and FIONREAD: a datagram to ourselves over lo0 */
		struct sockaddr_in me;
		memset(&me, 0, sizeof me);
		me.sin_len = sizeof me;
		me.sin_family = AF_INET;
		me.sin_addr.s_addr = htonl(0x7f000001u);
		me.sin_port = htons(47123);
		EXPECT(bind(s, (struct sockaddr *)&me, sizeof me) == 0, "bind 127.0.0.1:47123: errno %d", errno);
		int on = 1, avail = -1;
		EXPECT(ioctl(s, FIONBIO, &on) == 0, "FIONBIO on: errno %d", errno);
		char buf[256];
		errno = 0;
		EXPECT(recv(s, buf, sizeof buf, 0) == -1 && (errno == EWOULDBLOCK || errno == EAGAIN), "recv on an empty non-blocking socket: errno %d", errno);
		EXPECT(ioctl(s, FIONREAD, &avail) == 0 && avail == 0, "FIONREAD empty: %d", avail);
		memset(buf, 0x5a, 100);
		EXPECT(sendto(s, buf, 100, 0, (struct sockaddr *)&me, sizeof me) == 100, "sendto self: errno %d", errno);
		int tries = 0;
		do { avail = -1; ioctl(s, FIONREAD, &avail); } while (avail == 0 && ++tries < 1000);
		EXPECT(avail == 100, "FIONREAD after a 100-byte datagram: %d", avail);
		EXPECT(recv(s, buf, sizeof buf, 0) == 100, "recv the datagram");
		EXPECT(ioctl(s, FIONREAD, &avail) == 0 && avail == 0, "FIONREAD after recv: %d", avail);
		on = 0;
		EXPECT(ioctl(s, FIONBIO, &on) == 0, "FIONBIO off");
		errno = 0;
		EXPECT(ioctl(s, 0x20006699ul, NULL) == -1 && errno == ENOTTY, "unknown request: errno %d", errno);
		socketclose(s);
	}
	errno = 0;
	int dummy = 0;
	EXPECT(ioctl(1, FIONREAD, &dummy) == -1 && errno == ENOTTY, "ioctl on stdout: errno %d", errno);

	if (netctl_mine) cellNetCtlTerm();
	if (netctl_mod && netctl_mine) cellSysmoduleUnloadModule(CELL_SYSMODULE_NETCTL);
	/* The network is left up: sys_net_initialize_network returns 0 even when another part of the
	 * process (the loader hook in a ps3dk-run run) already brought it up, so "started here" cannot be
	 * trusted, and finalizing would cut that other user's connections.  Process exit releases it. */
	(void)net_mine;
	printf(failures ? "NETIF_FAIL %d\n" : "NETIF_OK\n", failures);
	return failures != 0;
}
