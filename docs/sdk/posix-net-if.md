# POSIX network interfaces (`net/if.h`, `ifaddrs.h`, `sys/ioctl.h`)

These live in `libnet` (`-lnet_stub`) and use netctl (`-lnetctl_stub`). PPU only.

Ported network code often asks the system which interfaces it has and what
their addresses are, or switches a socket to non-blocking with `ioctl`. lv2
has no interface table of its own to ask. netctl knows the network device and
its configuration, so these calls build their answers from netctl.

## The interfaces

| Index | Name | Address | Flags |
|---|---|---|---|
| 1 | `lo0` | 127.0.0.1/8 | `IFF_UP`, `IFF_LOOPBACK`, `IFF_RUNNING`, `IFF_MULTICAST`; MTU 16384 |
| 2 | `eth0` (wired) or `wlan0` (wireless) | netctl's IP address and netmask, once it reports `CELL_NET_CTL_STATE_IPObtained` | `IFF_UP`, `IFF_BROADCAST`, `IFF_MULTICAST`, plus `IFF_RUNNING` while the link is up; netctl's MTU |

Before the device has an address it is still listed, without one. When netctl
does not report the device at all, as with the network switched off, it is
listed as `eth0`, not running.

## Before calling them

Load the NETCTL module and call `cellNetCtlInit`, as for any netctl use:

```c
cellSysmoduleLoadModule(CELL_SYSMODULE_NETCTL);
cellNetCtlInit();
```

Without that, the device cannot be named:

- `getifaddrs` fails with `ENETDOWN`;
- `if_nameindex` lists only `lo0`;
- name lookups know only `lo0`.

## `getifaddrs`

`getifaddrs(&list)` returns `lo0` and the device. Each entry carries its
`ifa_flags`, and, when it has an address, `ifa_addr`, `ifa_netmask` and
`ifa_broadaddr` (the address with the host bits set) as `AF_INET`
`sockaddr_in`. Free the list with `freeifaddrs`.

## `ioctl`

`ioctl(fd, request, arg)` works on sockets. Any other descriptor fails with
`ENOTTY`.

| Request | `arg` | Result |
|---|---|---|
| `FIONBIO` | `int *` | nonzero: non-blocking (lv2's `SO_NBIO`); zero: blocking again |
| `FIONREAD` | `int *` | bytes a `recv` would return now without blocking, at most 65536 |
| `SIOCGIFCONF` | `struct ifconf *` | one `struct ifreq` (name and IPv4 address) per interface with an address; with `ifc_buf` NULL, `ifc_len` is set to the size the list needs |
| `SIOCGIFADDR`, `SIOCGIFNETMASK`, `SIOCGIFBRDADDR` | `struct ifreq *` with `ifr_name` set | that interface's address; `EADDRNOTAVAIL` while it has none |
| `SIOCGIFFLAGS`, `SIOCGIFMTU` | `struct ifreq *` | its flags or MTU |

An unknown interface name fails with `ENXIO`, and any other request with
`ENOTTY`.

`FIONREAD` peeks without blocking into a 64 KiB scratch buffer. The data stays
queued. For UDP the result is the size of the next datagram. For TCP it is the
bytes queued, up to 64 KiB.

## Costs

Every call asks netctl again, a few system calls each time, and nothing is
cached. So an address change shows up at once. Call them when the answer is
needed, not in a per-frame loop.

## When to use them

Use them for code being ported that discovers its addresses with
`getifaddrs` or `SIOCGIFCONF`, or sets non-blocking mode with
`ioctl(FIONBIO)`. Native code can call netctl and `setsockopt(SO_NBIO)`
directly.

## Sample

`samples/network/hello-ppu-netif` checks `getifaddrs`, `if_nameindex` and the
`SIOCGIF*` requests against netctl's own answers, and checks the refusals. It
also sends a datagram to itself over `lo0` to check `FIONBIO` and `FIONREAD`.
It starts netctl only when nothing else has, and stops it again only then. It
starts the network but never shuts it down: `sys_net_initialize_network`
returns 0 even when another part of the process (a loader's run hook, for
example) already brought it up, so the sample cannot tell the network is its
own, and shutting it down would cut that other user's connections; process
exit releases it. It prints `NETIF_OK`.

Verified on RPCS3 and on the console (2026-12-11, over Wi-Fi: `wlan0` with
its address, netmask and broadcast matching netctl's).
