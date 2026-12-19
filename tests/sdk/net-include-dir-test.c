/*
 * net-include-dir-test.c - the <net/...> wrappers must not hide the C
 * library or SDK headers of the same name when a build puts
 * $PS3DK/ppu/include/net on the include path (PSL1GHT-era Makefiles do):
 * <errno.h>, <netdb.h> and <poll.h> then resolve to net/errno.h,
 * net/netdb.h and net/poll.h, which must forward to the real headers.
 *
 * Compiled (not run) by net-include-dir-test.sh, with and without that
 * directory on the path.
 */
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <net/net.h>
#include <net/errno.h>
#include <net/netdb.h>
#include <net/poll.h>

int probe(const char *host)
{
	struct pollfd p = { 0, POLLIN, 0 };
	struct hostent *h = gethostbyname(host);
	return errno + EINTR + EWOULDBLOCK + EINPROGRESS + NET_EINTR +
	       poll(&p, 1, 0) + (h != 0);
}
