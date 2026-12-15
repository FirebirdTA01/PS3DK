/* SPDX-License-Identifier: BSD-2-Clause
 * Raw sys_net error numbers; BSD calls translate these to native errno.
 *
 * A build that puts $PS3DK/ppu/include/net on the include path (PSL1GHT-era
 * Makefiles do) finds this file for <errno.h>, so it first provides what the
 * C library's <errno.h> does: errno, EINTR, EWOULDBLOCK and the rest stay
 * declared, and the NET_E* names below come along.  It does that the way
 * newlib's <errno.h> does, under the same include guard: error_t and
 * <sys/errno.h>.  That works in any include-path order (the C library's
 * directory before or after this one, -isystem or -idirafter), where an
 * #include_next <errno.h> would find nothing when the C library's directory
 * comes first.  Either header may be included first; the shared guard keeps
 * the second from repeating anything. */
#ifndef __ERRNO_H__
#define __ERRNO_H__
#ifndef __error_t_defined
typedef int error_t;
#define __error_t_defined 1
#endif
#include <sys/errno.h>
#endif

#ifndef __PS3DK_NET_ERRNO_H__
#define __PS3DK_NET_ERRNO_H__
#define NET_EPERM 1
#define NET_ENOENT 2
#define NET_ESRCH 3
#define NET_EINTR 4
#define NET_EIO 5
#define NET_ENXIO 6
#define NET_E2BIG 7
#define NET_ENOEXEC 8
#define NET_EBADF 9
#define NET_ECHILD 10
#define NET_EDEADLK 11
#define NET_ENOMEM 12
#define NET_EACCES 13
#define NET_EFAULT 14
#define NET_ENOTBLK 15
#define NET_EBUSY 16
#define NET_EEXIST 17
#define NET_EXDEV 18
#define NET_ENODEV 19
#define NET_ENOTDIR 20
#define NET_EISDIR 21
#define NET_EINVAL 22
#define NET_ENFILE 23
#define NET_EMFILE 24
#define NET_ENOTTY 25
#define NET_ETXTBSY 26
#define NET_EFBIG 27
#define NET_ENOSPC 28
#define NET_ESPIPE 29
#define NET_EROFS 30
#define NET_EMLINK 31
#define NET_EPIPE 32
#define NET_EDOM 33
#define NET_ERANGE 34
#define NET_EAGAIN 35
#define NET_EWOULDBLOCK NET_EAGAIN
#define NET_EINPROGRESS 36
#define NET_EALREADY 37
#define NET_ENOTSOCK 38
#define NET_EDESTADDRREQ 39
#define NET_EMSGSIZE 40
#define NET_EPROTOTYPE 41
#define NET_ENOPROTOOPT 42
#define NET_EPROTONOSUPPORT 43
#define NET_ESOCKTNOSUPPORT 44
#define NET_EOPNOTSUPP 45
#define NET_EPFNOSUPPORT 46
#define NET_EAFNOSUPPORT 47
#define NET_EADDRINUSE 48
#define NET_EADDRNOTAVAIL 49
#define NET_ENETDOWN 50
#define NET_ENETUNREACH 51
#define NET_ENETRESET 52
#define NET_ECONNABORTED 53
#define NET_ECONNRESET 54
#define NET_ENOBUFS 55
#define NET_EISCONN 56
#define NET_ENOTCONN 57
#define NET_ESHUTDOWN 58
#define NET_ETOOMANYREFS 59
#define NET_ETIMEDOUT 60
#define NET_ECONNREFUSED 61
#define NET_ELOOP 62
#define NET_ENAMETOOLONG 63
#define NET_EHOSTDOWN 64
#define NET_EHOSTUNREACH 65
#define NET_ENOTEMPTY 66
#define NET_EPROCLIM 67
#define NET_EUSERS 68
#define NET_EDQUOT 69
#define NET_ESTALE 70
#define NET_EREMOTE 71
#define NET_EBADRPC 72
#define NET_ERPCMISMATCH 73
#define NET_EPROGUNAVAIL 74
#define NET_EPROGMISMATCH 75
#define NET_EPROCUNAVAIL 76
#define NET_ENOLCK 77
#define NET_ENOSYS 78
#define NET_EFTYPE 79
#define NET_EAUTH 80
#define NET_ENEEDAUTH 81
#define NET_EIDRM 82
#define NET_ENOMSG 83
#define NET_EOVERFLOW 84
#define NET_EILSEQ 85
#define NET_ENOTSUP 86
#define NET_ECANCELED 87
#define NET_EBADMSG 88
#define NET_ENODATA 89
#define NET_ENOSR 90
#define NET_ENOSTR 91
#define NET_ETIME 92
#define NET_ELAST 92
#endif
