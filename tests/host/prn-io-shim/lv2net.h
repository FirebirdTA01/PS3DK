/* Host test shim for <sys/socket.h>: provides socketclose() on a POSIX host.
 * Force-included by prn-io-test.sh before the test driver sees prn_net.h. */
#ifndef PRN_SHIM_LV2NET_H
#define PRN_SHIM_LV2NET_H

#include <unistd.h>

#ifndef socketclose
#define socketclose(f) close(f)
#endif

#endif
