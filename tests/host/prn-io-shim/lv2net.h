/* Host test shim for <sys/socket.h>: provides socketclose() on a POSIX host.
 * Force-included by prn-io-test.sh before the test driver sees prn_net.h. */
#ifndef PRN_SHIM_LV2NET_H
#define PRN_SHIM_LV2NET_H

#include <sys/socket.h>
#include <unistd.h>

/* Every send() writes at most 4093 bytes: prn_send_all must carry on after a
 * short write, which a socket pair would rarely produce by itself. */
static inline ssize_t prn_shim_send(int fd, const void *p, size_t n, int flags)
{
    return send(fd, p, n > 4093 ? 4093 : n, flags);
}
#define send(fd, p, n, flags) prn_shim_send(fd, p, n, flags)

#ifndef socketclose
#define socketclose(f) close(f)
#endif

#endif
