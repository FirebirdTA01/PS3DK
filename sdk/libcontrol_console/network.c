/* libcontrol_console: the TCP console server.  Each client that connects
 * becomes a console connection (it gets the usual greeting; its lines are run
 * as commands; replies go back over the socket).  Everything is driven from
 * cellConsolePoll: a recurring task accepts new clients and drops closed ones,
 * and sockets are only read when select() says data is waiting, so Poll never
 * blocks.  Linking this file brings in the platform's socket library. */
#include <cell/control_console.h>

#include "console_internal.h"

#include <string.h>

#ifdef __PPU__
#include <cell/libnet.h>
#include <cell/sysmodule.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#define CCN_CLOSE(fd) socketclose(fd)
#define CCN_SELECT socketselect
#else
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define CCN_CLOSE(fd) close(fd)
#define CCN_SELECT select
#endif

#ifdef MSG_NOSIGNAL
#define CCN_SEND_FLAGS MSG_NOSIGNAL /* a hung-up client must not raise SIGPIPE */
#else
#define CCN_SEND_FLAGS 0
#endif

#define CCN_MAX_CLIENTS 8
#define CCN_LINE_MAX 4096
#define CCN_BACKLOG 5
/* A send that makes no progress waits this long for room, at most this many
 * times in a row; a client that stays stuck is dropped instead of holding the
 * application inside its console poll. */
#define CCN_SEND_WAIT_MS 100
#define CCN_SEND_STALLS 10

typedef struct ccn_client {
	int used;
	int fd;
	int closed;            /* the peer hung up or the socket failed: removed by the next accept pass */
	int removed;           /* the console connection is gone already (cellConsoleConnectionRemove): its
	                          handle may belong to a new connection now and must not be removed again */
	unsigned int handle;   /* its console connection */
	size_t len;            /* bytes waiting in buf */
	char buf[CCN_LINE_MAX];
	char line[CCN_LINE_MAX + 1]; /* a full buffer with no newline, plus its terminator */
} ccn_client;

static struct {
	int initialized;
	int listen_fd;
	int task_added;
	ccn_client clients[CCN_MAX_CLIENTS];
} ccn = {0, -1, 0, {{0}}};

/* Is data (or a connection, or a hang-up) waiting on fd?  Never blocks. */
static int ccn_ready(int fd)
{
	fd_set set;
	struct timeval zero = {0, 0};
	FD_ZERO(&set);
	FD_SET(fd, &set);
	return CCN_SELECT(fd + 1, &set, NULL, NULL, &zero) > 0 && FD_ISSET(fd, &set);
}

/* Can fd take more output within ms milliseconds? */
static int ccn_writable(int fd, int ms)
{
	fd_set set;
	struct timeval wait = {0, ms * 1000};
	FD_ZERO(&set);
	FD_SET(fd, &set);
	return CCN_SELECT(fd + 1, NULL, &set, NULL, &wait) > 0 && FD_ISSET(fd, &set);
}

/* ---- the connection callbacks ---------------------------------------------------------- */
static void ccn_write(void *priv, const char *buf, int len)
{
	ccn_client *c = priv;
	int stalls = 0;
	while (len > 0 && !c->closed) {
		/* Never block in send: a client that stops reading must not stop the application. */
		int n = (int)send(c->fd, buf, (size_t)len, CCN_SEND_FLAGS | MSG_DONTWAIT);
		if (n > 0) {
			buf += n;
			len -= n;
			stalls = 0;
			continue;
		}
		/* No progress: a full send buffer or a failed socket.  Wait a little for room;
		 * a socket that stays full, or keeps failing, is dropped. */
		if (n == 0 || ++stalls > CCN_SEND_STALLS || !ccn_writable(c->fd, CCN_SEND_WAIT_MS)) {
			c->closed = 1;
			break;
		}
	}
}

/* Hand over the next complete line, reading what has arrived when the buffer holds none. */
static int ccn_read_line(void *priv, char **out)
{
	ccn_client *c = priv;
	for (;;) {
		char *nl = c->len ? memchr(c->buf, '\n', c->len) : NULL;
		if (nl || c->len == sizeof c->buf) {
			/* a full buffer with no newline is handed over as one line */
			size_t n = nl ? (size_t)(nl - c->buf) : c->len;
			size_t used = nl ? n + 1 : n;
			memcpy(c->line, c->buf, n);
			c->line[n] = '\0';
			memmove(c->buf, c->buf + used, c->len - used);
			c->len -= used;
			*out = c->line;
			return (int)n;
		}
		if (c->closed || !ccn_ready(c->fd))
			return 0;
		int got = (int)recv(c->fd, c->buf + c->len, sizeof c->buf - c->len, 0);
		if (got <= 0) {
			c->closed = 1; /* the rest of a last unterminated line is dropped with the client */
			return 0;
		}
		c->len += (size_t)got;
	}
}

static void ccn_flush(void *priv) { (void)priv; }

/* ---- accepting and dropping clients ---------------------------------------------------------------- */
static void ccn_drop(ccn_client *c)
{
	if (!c->removed)
		cellConsoleConnectionRemove(c->handle);
	CCN_CLOSE(c->fd);
	memset(c, 0, sizeof *c);
}

/* Told of every removed console connection: if it was one of our clients, the
 * socket is closed and the slot freed by the next accept pass. */
static void ccn_removed(void *conn_priv)
{
	for (int i = 0; i < CCN_MAX_CLIENTS; ++i)
		if (ccn.clients[i].used && conn_priv == &ccn.clients[i]) {
			ccn.clients[i].removed = 1;
			ccn.clients[i].closed = 1;
		}
}

static void ccn_task(void *priv)
{
	(void)priv;
	for (int i = 0; i < CCN_MAX_CLIENTS; ++i)
		if (ccn.clients[i].used && ccn.clients[i].closed)
			ccn_drop(&ccn.clients[i]);
	while (ccn.listen_fd >= 0 && ccn_ready(ccn.listen_fd)) {
		int fd = accept(ccn.listen_fd, NULL, NULL);
		if (fd < 0)
			break;
		ccn_client *c = NULL;
		for (int i = 0; i < CCN_MAX_CLIENTS && !c; ++i)
			if (!ccn.clients[i].used)
				c = &ccn.clients[i];
		if (!c) {
			static const char full[] = "Too many console connections\n";
			send(fd, full, sizeof full - 1, CCN_SEND_FLAGS);
			CCN_CLOSE(fd);
			continue;
		}
		memset(c, 0, sizeof *c);
		c->used = 1;
		c->fd = fd;
		unsigned int h = cellConsoleConnectionAdd(c, ccn_write, ccn_read_line, ccn_flush);
		if (h >= CELL_CONSOLE_MAX_CONNECTIONS) { /* the console's own table is full */
			CCN_CLOSE(fd);
			memset(c, 0, sizeof *c);
			continue;
		}
		c->handle = h;
	}
}

/* ---- the public calls ---------------------------------------------------------------------------------- */
unsigned int cellConsoleNetworkInitialize(void)
{
	if (!cc_initialized())
		return (unsigned int)CELL_CONSOLE_NOT_INITIALIZED;
	if (ccn.initialized)
		return CELL_CONSOLE_OK;
#ifdef __PPU__
	/* Both may already be done by the application or a debugging hook; that is fine. */
	cellSysmoduleLoadModule(CELL_SYSMODULE_NET);
	sys_net_initialize_network();
#endif
	ccn.initialized = 1;
	return CELL_CONSOLE_OK;
}

unsigned int cellConsoleNetworkServerInit(int iPort)
{
	if (!cc_initialized())
		return (unsigned int)CELL_CONSOLE_NOT_INITIALIZED;
	if (ccn.listen_fd >= 0)
		return CELL_CONSOLE_OK; /* already serving */
	if (iPort <= 0)
		iPort = CELL_CONSOLE_DEFAULT_NETWORK_PORT;
	if (iPort > 65535)
		return (unsigned int)CELL_CONSOLE_EINVAL;
	unsigned int r = cellConsoleNetworkInitialize();
	if (r != CELL_CONSOLE_OK)
		return r;
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return (unsigned int)CELL_CONSOLE_IO_ERROR;
	int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof addr);
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)iPort);
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(fd, CCN_BACKLOG) != 0) {
		CCN_CLOSE(fd);
		return (unsigned int)CELL_CONSOLE_IO_ERROR;
	}
	ccn.listen_fd = fd;
	if (!ccn.task_added) {
		r = cellConsoleRecurringTaskAdd(&ccn, ccn_task, 0);
		if (r != CELL_CONSOLE_OK) {
			CCN_CLOSE(fd);
			ccn.listen_fd = -1;
			return r;
		}
		ccn.task_added = 1;
	}
	/* Keep accepting while the application is paused: a host that paused it and hung
	 * up must not leave it paused with no way for another host to resume it. */
	cc_pause_service_set(ccn_task, &ccn);
	cc_remove_hook_set(ccn_removed);
	return CELL_CONSOLE_OK;
}
