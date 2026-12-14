/* SPDX-License-Identifier: BSD-2-Clause
 * Explicit raw-PRX compatibility API. Tagged BSD descriptors are rejected.
 */
#include <net/net.h>
#include <cell/sysmodule.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include "net_hold.h"
int *netErrnoLoc(void) { return _sys_net_errno_loc(); }
int *netHErrnoLoc(void) { return _sys_net_h_errno_loc(); }
static int raw_fd_ok(int fd)
{
    if (fd >= 0 && !(fd & SOCKET_FD_MASK)) return 1;
    int *e = _sys_net_errno_loc(); if (e) *e = 9;
    return 0;
}
static int load_net(void) { return cellSysmoduleLoadModule(CELL_SYSMODULE_NET); }
static int unload_net(void) { return cellSysmoduleUnloadModule(CELL_SYSMODULE_NET); }
/* Exactly the load, init and unload sequence this API has always made,
 * unless the profiler holds the network (net_hold.h). */
int netInitialize(void)
{
    uint32_t bytes;
    void *pool = __ps3dk_net_default_pool(&bytes);
    return __ps3dk_net_legacy_init(pool, bytes, load_net, unload_net);
}
int netDeinitialize(void)
{
    return __ps3dk_net_legacy_deinit();
}
int netInitializeNetworkEx(netInitParam *p)
{
    if (!p) return sys_net_initialize_network_ex(NULL);
    sys_net_initialize_parameter_t native = {(void *)(uintptr_t)p->memory, p->memory_size, p->flags};
    return sys_net_initialize_network_ex(&native);
}
int netFinalizeNetwork(void) { return sys_net_finalize_network(); }
int netShowIfConfig(void) { return sys_net_show_ifconfig(); }
int netShowNameServer(void) { return sys_net_show_nameserver(); }
int netShowRoute(void) { return sys_net_show_route(); }
extern int __ps3dk_raw_socket(int domain, int type, int protocol);
int netSocket(int domain, int type, int protocol)
{ return __ps3dk_raw_socket(domain, type, protocol); }
extern int __ps3dk_raw_accept(int fd, const struct sockaddr *a, socklen_t *n);
int netAccept(int fd, const struct sockaddr *a, socklen_t *n)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_accept(fd, a, n); }
extern int __ps3dk_raw_bind(int fd, const struct sockaddr *a, socklen_t n);
int netBind(int fd, const struct sockaddr *a, socklen_t n)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_bind(fd, a, n); }
extern int __ps3dk_raw_connect(int fd, const struct sockaddr *a, socklen_t n);
int netConnect(int fd, const struct sockaddr *a, socklen_t n)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_connect(fd, a, n); }
extern int __ps3dk_raw_listen(int fd, int backlog);
int netListen(int fd, int backlog)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_listen(fd, backlog); }
extern int __ps3dk_raw_socketclose(int fd);
int netClose(int fd)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_socketclose(fd); }
extern int __ps3dk_raw_shutdown(int fd, int how);
int netShutdown(int fd, int how)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_shutdown(fd, how); }
extern int32_t __ps3dk_raw_send(int fd, const void *b, size_t n, int f);
ssize_t netSend(int fd, const void *b, size_t n, int f)
{ if (n > INT_MAX) { net_errno = NET_EMSGSIZE; return -1; } if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_send(fd, b, n, f); }
extern int32_t __ps3dk_raw_recv(int fd, void *b, size_t n, int f);
ssize_t netRecv(int fd, void *b, size_t n, int f)
{ if (n > INT_MAX) { net_errno = NET_EMSGSIZE; return -1; } if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_recv(fd, b, n, f); }
extern int32_t __ps3dk_raw_sendto(int fd, const void *b, size_t n, int f, const struct sockaddr *a, socklen_t l);
ssize_t netSendTo(int fd, const void *b, size_t n, int f, const struct sockaddr *a, socklen_t l)
{ if (n > INT_MAX) { net_errno = NET_EMSGSIZE; return -1; } if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_sendto(fd, b, n, f, a, l); }
extern int32_t __ps3dk_raw_recvfrom(int fd, void *b, size_t n, int f, struct sockaddr *a, socklen_t *l);
ssize_t netRecvFrom(int fd, void *b, size_t n, int f, struct sockaddr *a, socklen_t *l)
{ if (n > INT_MAX) { net_errno = NET_EMSGSIZE; return -1; } if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_recvfrom(fd, b, n, f, a, l); }
extern int32_t __ps3dk_raw_sendmsg(int fd, const struct net_msghdr *m, int f);
ssize_t netSendMsg(int fd, const struct net_msghdr *m, int f)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_sendmsg(fd, m, f); }
extern int32_t __ps3dk_raw_recvmsg(int fd, struct net_msghdr *m, int f);
ssize_t netRecvMsg(int fd, struct net_msghdr *m, int f)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_recvmsg(fd, m, f); }
extern int __ps3dk_raw_getsockname(int fd, struct sockaddr *a, socklen_t *n);
int netGetSockName(int fd, struct sockaddr *a, socklen_t *n)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_getsockname(fd, a, n); }
extern int __ps3dk_raw_getpeername(int fd, struct sockaddr *a, socklen_t *n);
int netGetPeerName(int fd, struct sockaddr *a, socklen_t *n)
{ if (!raw_fd_ok(fd)) return -1; return __ps3dk_raw_getpeername(fd, a, n); }
/* lv2 reads and writes SO_RCVTIMEO / SO_SNDTIMEO as {s64 sec; s64 usec}.  Under
 * ILP32 struct timeval is {time_t sec; long usec; 4 bytes of padding}: the same
 * size, but lv2 would take usec from the usec word and the padding.  Convert, as
 * setsockopt(), getsockopt(), select() and netSelect() do, with the same checks:
 * a timeout option needs exactly a struct timeval to set and room for one to
 * read, and 0 <= tv_usec < 1000000 (NET_EFAULT / NET_EINVAL otherwise). */
struct raw_timeval { int64_t sec, usec; };
static int raw_timeout_option(int level, int option)
{ return level == SOL_SOCKET && (option == SO_RCVTIMEO || option == SO_SNDTIMEO); }
extern int __ps3dk_raw_getsockopt(int fd, int level, int option, void *value, socklen_t *len);
int netGetSockOpt(int fd, int level, int option, void *value, socklen_t *len)
{
    struct raw_timeval wire = {0, 0};
    socklen_t wire_len = sizeof(wire);
    int ret;
    if (!raw_fd_ok(fd)) return -1;
    if (!raw_timeout_option(level, option))
        return __ps3dk_raw_getsockopt(fd, level, option, value, len);
    if (!value || !len) { net_errno = NET_EFAULT; return -1; }
    if (*len < sizeof(struct timeval)) { net_errno = NET_EINVAL; return -1; }
    ret = __ps3dk_raw_getsockopt(fd, level, option, &wire, &wire_len);
    if (ret >= 0) {
        struct timeval t;
        memset(&t, 0, sizeof(t));
        t.tv_sec = (time_t)wire.sec;
        t.tv_usec = (suseconds_t)wire.usec;
        memcpy(value, &t, sizeof(t));
        *len = sizeof(t);
    }
    return ret;
}
extern int __ps3dk_raw_setsockopt(int fd, int level, int option, const void *value, socklen_t len);
int netSetSockOpt(int fd, int level, int option, const void *value, socklen_t len)
{
    struct raw_timeval wire;
    if (!raw_fd_ok(fd)) return -1;
    if (raw_timeout_option(level, option)) {
        struct timeval t;
        if (!value) { net_errno = NET_EFAULT; return -1; }
        if (len != sizeof(t)) { net_errno = NET_EINVAL; return -1; }
        memcpy(&t, value, sizeof(t));
        if (t.tv_sec < 0 || t.tv_usec < 0 || t.tv_usec >= 1000000) {
            net_errno = NET_EINVAL;
            return -1;
        }
        wire.sec = t.tv_sec;
        wire.usec = t.tv_usec;
        value = &wire;
        len = sizeof(wire);
    }
    return __ps3dk_raw_setsockopt(fd, level, option, value, len);
}
extern uint32_t __ps3dk_raw_gethostbyname(const char *);
extern uint32_t __ps3dk_raw_gethostbyaddr(const char *, socklen_t, int);
struct net_hostent *netGetHostByName(const char *name)
{ return (void *)(uintptr_t)__ps3dk_raw_gethostbyname(name); }
struct net_hostent *netGetHostByAddr(const char *a, socklen_t n, int t)
{ return (void *)(uintptr_t)__ps3dk_raw_gethostbyaddr(a, n, t); }
extern int __ps3dk_raw_socketpoll(struct pollfd *, nfds_t, int);
int netPoll(struct pollfd *fds, nfds_t n, int timeout)
{
    unsigned i;
    if (!fds && n) { net_errno = 14; return -1; }
    for (i = 0; i < n; ++i) if (fds[i].fd >= 0 && !raw_fd_ok(fds[i].fd)) return -1;
    return __ps3dk_raw_socketpoll(fds, n, timeout);
}
extern int __ps3dk_raw_socketselect(int, fd_set *, fd_set *, fd_set *, struct raw_timeval *);
int netSelect(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t)
{
    struct raw_timeval wire;
    if (n < 0 || n > FD_SETSIZE) { net_errno = 22; return -1; }
    if (t) { wire.sec = t->tv_sec; wire.usec = t->tv_usec; }
    return __ps3dk_raw_socketselect(n, r, w, e, t ? &wire : NULL);
}

/* Historical exported spellings, including their original capitalization. */
int netAbortResolver(sys_net_thread_id_t t, int f)
{ return sys_net_abort_resolver(t, f); }
extern int __ps3dk_raw_sys_net_abort_socket(int, int);
int netAbortSocket(int s, int f)
{ if (!raw_fd_ok(s)) return -1; return __ps3dk_raw_sys_net_abort_socket(s, f); }
int netCloseDump(int id, int *f)
{ return sys_net_close_dump(id, f); }
int netFreethreadContext(sys_net_thread_id_t t, int f)
{ return sys_net_free_thread_context(t, f); }
int netGetLibNameServer(struct in_addr *a, struct in_addr *b)
{ return sys_net_get_lib_name_server(a, b); }
int netGetNetEmuTestParam(sys_net_test_param_t *p)
{ return sys_net_get_netemu_test_param(p); }
int netGetTestParam(sys_net_test_param_t *p)
{ return sys_net_get_test_param(p); }
int netGetUdpp2pTestparam(sys_net_test_param_t *p)
{ return sys_net_get_udpp2p_test_param(p); }
int netIfCtl(int i, int c, void *p, int n)
{ return sys_net_if_ctl(i, c, p, n); }
int netOpenDump(int n, int f)
{ return sys_net_open_dump(n, f); }
int netReadDump(int i, void *b, int n, int *f)
{ return sys_net_read_dump(i, b, n, f); }
int netSetResolverConfigurations(int a, int b, int c)
{ return sys_net_set_resolver_configurations(a, b, c); }
int netSetTestParam(sys_net_test_param_t *p)
{ return sys_net_set_test_param(p); }
int netSetUdpp2pTestParam(sys_net_test_param_t *p)
{ return sys_net_set_udpp2p_test_param(p); }
int netSetlibNameServer(struct in_addr *a, struct in_addr *b)
{ return sys_net_set_lib_name_server(a, b); }
int netSetnetemutestparam(sys_net_test_param_t *p)
{ return sys_net_set_netemu_test_param(p); }
int netShowNameserver(void)
{ return sys_net_show_nameserver(); }
