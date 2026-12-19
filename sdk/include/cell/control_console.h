/* <cell/control_console.h> - the control console: a small command line that an
 * application offers to a host over one or more connections.  A connection is
 * any line-based byte stream the application supplies (three callbacks: write,
 * read one line, flush).  Registered input processors handle commands;
 * recurring tasks run once per cellConsolePoll.
 *
 * Link with -lcontrol_console_ppu.
 *
 * Results: CELL_CONSOLE_OK or one of the CELL_CONSOLE_* codes below.  The
 * functions return them as unsigned int, so compare with ==, not < 0.
 *
 * Threading: call the console from one thread (normally the one that calls
 * cellConsolePoll each frame). */
#ifndef CELL_CONTROL_CONSOLE_H
#define CELL_CONTROL_CONSOLE_H

#include <stdlib.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- results ----------------------------------------------------------------- */
#define CELL_CONSOLE_OK              0
#define CELL_CONSOLE_NOT_INITIALIZED (-1) /* called before cellConsoleInit */
#define CELL_CONSOLE_EINVAL          (-2) /* bad argument or unknown handle */
#define CELL_CONSOLE_ENOMEM          (-3) /* allocation failed or a table is full */
#define CELL_CONSOLE_IO_ERROR        (-4) /* the transport failed */
#define CELL_CONSOLE_ERROR_BASE      (-16)

/* ---- limits -------------------------------------------------------------------- */
#define CELL_CONSOLE_MAX_CONNECTIONS 16
#define CELL_CONSOLE_DEFAULT_PORT    1713
#define CELL_CONSOLE_DEFAULT_NETWORK_PORT CELL_CONSOLE_DEFAULT_PORT

/* ---- callbacks ----------------------------------------------------------------- */
typedef void *(*CellConsoleCustomMemalign)(size_t uiAlign, size_t uiSize);
typedef void (*CellConsoleCustomFree)(void *pvAddress);

/* A connection's transport.  write sends iLength bytes; readLine stores a
 * pointer to the next waiting line in *ppcBuffer and returns its length, or
 * returns 0 when no line is waiting (the line need not be NUL-terminated and
 * may end in '\n' or "\r\n"); flush pushes buffered output out. */
typedef void (*CellConsoleWrite)(void *pvPrivateData, const char *pcBuffer, int iLength);
typedef int (*CellConsoleReadLine)(void *pvPrivateData, char **ppcBuffer);
typedef void (*CellConsoleFlush)(void *pvPrivateData);

/* What an input processor did with a line. */
typedef enum CellConsoleInputProcessorResult {
	CELL_CONSOLE_INPUT_PROCESSED = 0,    /* handled */
	CELL_CONSOLE_NEED_NEXT_INPUT = 1,    /* send this processor the connection's next line too */
	CELL_CONSOLE_INPUT_NOT_PROCESSED = 2 /* not handled: offer the line to the next processor */
} CellConsoleInputProcessorResult;

/* Called with the whole input line.  iContinuation is 0 for a line that
 * starts with the processor's keyword and 1 for a line it asked for by
 * returning CELL_CONSOLE_NEED_NEXT_INPUT. */
typedef CellConsoleInputProcessorResult (*CellConsoleInputProcessor)(unsigned int uiConnection, const char *pcInput,
                                                                     void *pvPrivateData, int iContinuation);
typedef void (*CellConsoleRecurringTask)(void *pvPrivateData);

/* ---- lifecycle ------------------------------------------------------------------- */
/* Initialize with the C library's allocator, or with the application's.  A
 * second call while initialized does nothing and returns CELL_CONSOLE_OK. */
unsigned int cellConsoleInit(void);
unsigned int cellConsoleInitWithAllocator(CellConsoleCustomMemalign memalignFunc, CellConsoleCustomFree freeFunc);
/* 1 when initialized, 0 otherwise. */
int cellConsoleInitialized(void);
/* The compatibility level a host requested on uiConnection with the
 * "_compatibility <level>" command; 0 when none was requested or the
 * connection is unknown. */
unsigned int cellConsoleGetCompatibility(unsigned int uiConnection);
/* Allocate and free through the console's allocator. */
void *cellConsoleMemalign(size_t uiAlign, size_t uiSize);
void cellConsoleFree(void *pvAddress);

/* ---- the TCP server -----------------------------------------------------------------
 * Link with -lnet_stub -lsysmodule_stub as well.  cellConsoleNetworkInitialize
 * loads and starts the network (it does not wait for an IP address);
 * cellConsoleNetworkServerInit(port) listens on the port (0 or less: 1713) and
 * calls it itself.  Each client that connects becomes a console connection;
 * cellConsolePoll accepts clients, runs their lines and drops those that hang
 * up.  Up to 8 clients; a second ServerInit while listening does nothing. */
unsigned int cellConsoleNetworkInitialize(void);
unsigned int cellConsoleNetworkServerInit(int iPort);

/* ---- connections and output --------------------------------------------------------- */
/* Add a connection; returns its handle (0 for the first) or an error code.
 * The console greets the new connection at once. */
unsigned int cellConsoleConnectionAdd(void *pvPrivateData, CellConsoleWrite writeFunc, CellConsoleReadLine readLineFunc,
                                      CellConsoleFlush flushFunc);
unsigned int cellConsoleConnectionRemove(unsigned int uiConnection);
/* Format and write to one connection (one write call; no flush). */
unsigned int cellConsolePrintf(unsigned int uiConnection, const char *pcFormat, ...)
	__attribute__((format(printf, 2, 3)));
unsigned int cellConsoleFlush(unsigned int uiConnection);

/* ---- input ------------------------------------------------------------------------- */
/* Read and run every waiting line on every connection, flush each connection,
 * then run the recurring tasks once.  While a host has paused the application
 * (the "pause" command) this does not return until "resume" or "step". */
unsigned int cellConsolePoll(void);
/* Run each line of pcBatch (iLength bytes) as input from uiConnection; returns
 * the number of lines run, or an error code. */
unsigned int cellConsoleProcessBatch(unsigned int uiConnection, const char *pcBatch, int iLength);

/* ---- commands and tasks -------------------------------------------------------------- */
/* Register a command: lines whose first word is pcKeyword go to processorFunc.
 * pcDescription is shown by "help"; pcUsage by "help <keyword>".  The strings
 * are copied. */
unsigned int cellConsoleInputProcessorAdd(const char *pcKeyword, const char *pcDescription, const char *pcUsage,
                                          void *pvPrivateData, CellConsoleInputProcessor processorFunc);
unsigned int cellConsoleInputProcessorRemove(void *pvPrivateData, const char *pcKeyword);
/* Run taskFunc(pvPrivateData) once per cellConsolePoll.  iPeriod is recorded
 * but does not change how often the task runs. */
unsigned int cellConsoleRecurringTaskAdd(void *pvPrivateData, CellConsoleRecurringTask taskFunc, int iPeriod);
unsigned int cellConsoleRecurringTaskRemove(void *pvPrivateData, CellConsoleRecurringTask taskFunc);

#ifdef __cplusplus
}
#endif

#endif /* CELL_CONTROL_CONSOLE_H */
