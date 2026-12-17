/* edge/libedgeanimtool/libedgeanimtool_logging.h - messages of libedgeanimtool.  Errors go to stderr, the others to
   stdout, unless the program has functions of its own.  */
#ifndef PS3DK_LIBEDGEANIMTOOL_LOGGING_H
#define PS3DK_LIBEDGEANIMTOOL_LOGGING_H

#include <stdarg.h>
#include <stddef.h>

namespace Edge {
namespace Tools {

typedef int (*LoggingFunc)(const char *msg, va_list args);

/* Like printf.  */
int LogInfo(const char *msg, ...);
int LogWarning(const char *msg, ...);
int LogError(const char *msg, ...);

/* These return the function before; NULL is the one of the library.  */
LoggingFunc SetInfoLoggingFunc(LoggingFunc infoFunc);
LoggingFunc SetWarningLoggingFunc(LoggingFunc warningFunc);
LoggingFunc SetErrorLoggingFunc(LoggingFunc errorFunc);

} // namespace Tools
} // namespace Edge

#endif
