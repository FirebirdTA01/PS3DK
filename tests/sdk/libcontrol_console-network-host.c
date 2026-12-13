/* Host test for libcontrol_console batch 4: the TCP console server, driven by
 * real TCP clients on 127.0.0.1.  Built and run by
 * tests/sdk/libcontrol_console-test.sh. */
#include <cell/control_console.h>
#include <cell/console/plugins/variable_tracker.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures, checks;
#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		++checks;                                                                                                      \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
		}                                                                                                              \
	} while (0)
#define ERR(code) ((unsigned int)(code))

static int port;

static void nap(void)
{
	struct timespec ts = {0, 2 * 1000 * 1000};
	nanosleep(&ts, NULL);
}

static int client(void)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
		close(fd);
		return -1;
	}
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	return fd;
}

/* Poll the console and collect what fd receives until `want` appears (or 400 rounds, about a second, pass). */
static char got[65536];
static size_t got_len;
static int pump(int fd, const char *want)
{
	got_len = 0;
	got[0] = '\0';
	for (int i = 0; i < 400; ++i) {
		cellConsolePoll();
		for (;;) {
			ssize_t n = recv(fd, got + got_len, sizeof got - 1 - got_len, 0);
			if (n <= 0)
				break;
			got_len += (size_t)n;
			got[got_len] = '\0';
		}
		if (want && strstr(got, want))
			return 1;
		nap();
	}
	return want ? 0 : 1;
}
static void say(int fd, const char *s) { send(fd, s, strlen(s), MSG_NOSIGNAL); }

/* Writes 16 MB to the asking connection: more than any socket buffer holds. */
static char flood_chunk[2049];
static CellConsoleInputProcessorResult flood_proc(unsigned int conn, const char *in, void *priv, int cont)
{
	(void)in, (void)priv, (void)cont;
	memset(flood_chunk, 'f', sizeof flood_chunk - 1);
	for (int i = 0; i < 8192; ++i)
		cellConsolePrintf(conn, "%s", flood_chunk);
	return CELL_CONSOLE_INPUT_PROCESSED;
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* A test that would hang (a blocked send, a pause nobody can end) fails instead. */
static void on_alarm(int sig)
{
	(void)sig;
	static const char m[] = "FAIL: timed out: a console poll never returned\n";
	(void)!write(1, m, sizeof m - 1);
	_exit(1);
}

/* Child side of the pause test: pause from one connection, hang up, resume from a new one. */
static int child_read(int fd, const char *want)
{
	char buf[4096];
	size_t len = 0;
	for (int i = 0; i < 2000; ++i) {
		ssize_t n = recv(fd, buf + len, sizeof buf - 1 - len, 0);
		if (n > 0) {
			len += (size_t)n;
			buf[len] = '\0';
			if (strstr(buf, want))
				return 1;
		}
		nap();
	}
	return 0;
}
static void pause_child(void)
{
	int c1 = client();
	if (c1 < 0 || !child_read(c1, "Type help for the command list.\n"))
		_exit(2);
	say(c1, "pause\n");
	for (int i = 0; i < 50; ++i)
		nap();
	close(c1); /* the host that paused the application is gone */
	for (int i = 0; i < 50; ++i)
		nap();
	int c2 = client();
	if (c2 < 0 || !child_read(c2, "Type help for the command list.\n"))
		_exit(3);
	say(c2, "resume\n");
	for (int i = 0; i < 50; ++i)
		nap();
	close(c2);
	_exit(0);
}

/* Removes the asking connection from inside its own command, as an application may,
 * then adds a connection of its own: the console hands it the slot just freed, so
 * it has the removed connection's handle number. */
static char local_out[256];
static void local_write(void *priv, const char *buf, int len)
{
	(void)priv;
	size_t have = strlen(local_out);
	if (len > 0 && have + (size_t)len < sizeof local_out)
		memcpy(local_out + have, buf, (size_t)len), local_out[have + (size_t)len] = '\0';
}
static int local_read(void *priv, char **out) { (void)priv, (void)out; return 0; }
static void local_flush(void *priv) { (void)priv; }
static unsigned int bye_conn, local_conn = ~0u;
static CellConsoleInputProcessorResult bye_proc(unsigned int conn, const char *in, void *priv, int cont)
{
	(void)in, (void)priv, (void)cont;
	bye_conn = conn;
	cellConsoleConnectionRemove(conn);
	local_conn = cellConsoleConnectionAdd(NULL, local_write, local_read, local_flush);
	return CELL_CONSOLE_INPUT_PROCESSED;
}

/* Has the server closed fd (recv sees end of stream)? */
static int closed_by_server(int fd)
{
	for (int i = 0; i < 200; ++i) {
		cellConsolePoll();
		char ch;
		ssize_t n = recv(fd, &ch, 1, 0);
		if (n == 0)
			return 1;
		nap();
	}
	return 0;
}

static CellConsoleInputProcessorResult echo_proc(unsigned int conn, const char *in, void *priv, int cont)
{
	(void)priv, (void)cont;
	cellConsolePrintf(conn, "echo[%s]\n", in);
	return CELL_CONSOLE_INPUT_PROCESSED;
}

int main(void)
{
	port = 40000 + (int)(getpid() % 20000);
	signal(SIGALRM, on_alarm);
	alarm(60);
	CHECK(cellConsoleNetworkInitialize() == ERR(CELL_CONSOLE_NOT_INITIALIZED), "NetworkInitialize before init");
	CHECK(cellConsoleNetworkServerInit(port) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "ServerInit before init");
	CHECK(cellConsoleInit() == CELL_CONSOLE_OK, "init");
	CHECK(cellConsoleNetworkServerInit(70000) == ERR(CELL_CONSOLE_EINVAL), "port out of range");
	CHECK(cellConsoleNetworkInitialize() == CELL_CONSOLE_OK, "NetworkInitialize");
	CHECK(cellConsoleNetworkInitialize() == CELL_CONSOLE_OK, "NetworkInitialize twice");
	CHECK(cellConsoleNetworkServerInit(port) == CELL_CONSOLE_OK, "ServerInit on %d", port);
	CHECK(cellConsoleNetworkServerInit(port) == CELL_CONSOLE_OK, "ServerInit again while listening");
	cellConsoleInputProcessorAdd("echo", "echo the line", "echo <text>", NULL, echo_proc);
	cellConsoleInputProcessorAdd("flood", "write 16 MB", "flood", NULL, flood_proc);
	cellConsoleInputProcessorAdd("bye", "remove this connection", "bye", NULL, bye_proc);
	static int32_t lives = 3;
	cellConsoleVariableAddInt32(cellConsoleVariableAddGroup("game"), "lives", "Lives", &lives);

	/* -- a client is greeted like any connection and its lines run as commands -- */
	int a = client();
	CHECK(a >= 0, "client connects");
	CHECK(pump(a, "Type help for the command list.\n") && strncmp(got, "<NEW_CONSOLE_CONNECTION>\n", 25) == 0,
	      "greeting: [%s]", got);
	say(a, "echo one two\n");
	CHECK(pump(a, "echo[echo one two]\n"), "a command runs and its reply comes back: [%s]", got);
	say(a, "set lives 9\n");
	pump(a, NULL);
	CHECK(lives == 9, "set over the network changes the variable (%d)", lives);
	say(a, "print lives\n");
	CHECK(pump(a, "(int32) lives: 9 (0x00000009)\n"), "print over the network: [%s]", got);
	say(a, "echo crlf\r\n");
	CHECK(pump(a, "echo[echo crlf]\n"), "a CRLF line: [%s]", got);
	say(a, "echo spl");
	pump(a, NULL);
	CHECK(!strstr(got, "echo[echo spl"), "half a line waits for its newline");
	say(a, "it\n");
	CHECK(pump(a, "echo[echo split]\n"), "the line completes across two sends: [%s]", got);
	say(a, "echo x\necho y\n");
	CHECK(pump(a, "echo[echo y]\n") && strstr(got, "echo[echo x]\n"), "two lines in one send");
	say(a, "frobnicate\n");
	CHECK(pump(a, "Unrecognized command\n"), "unknown command: [%s]", got);

	/* -- a line longer than the buffer arrives as one capped line, the rest as the next -- */
	static char longline[5000];
	memcpy(longline, "echo ", 5);
	memset(longline + 5, 'x', sizeof longline - 7);
	longline[sizeof longline - 2] = '\n';
	longline[sizeof longline - 1] = '\0';
	say(a, longline);
	CHECK(pump(a, "Unrecognized command\n") && strstr(got, "echo[echo xxxx"), "an over-long line is split, not lost");

	/* -- a second client has its own connection -- */
	int b = client();
	CHECK(b >= 0 && pump(b, "Type help for the command list.\n"), "second client greeted");
	say(b, "echo from b\n");
	CHECK(pump(b, "echo[echo from b]\n"), "second client's command");
	pump(a, NULL);
	CHECK(!strstr(got, "from b"), "replies go only to the asker");

	/* -- a client that hangs up is dropped; the others carry on -- */
	close(b);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();
	say(a, "echo still here\n");
	CHECK(pump(a, "echo[echo still here]\n"), "first client unaffected by the second hanging up");

	/* -- up to eight clients; a ninth is told and closed -- */
	int more[8], n_more = 0;
	for (int i = 0; i < 7; ++i) {
		more[n_more] = client();
		if (more[n_more] >= 0 && pump(more[n_more], "Type help for the command list.\n"))
			++n_more;
	}
	CHECK(n_more == 7, "seven more clients fit beside the first (got %d)", n_more);
	int ninth = client();
	CHECK(ninth >= 0 && pump(ninth, "Too many console connections\n"), "a ninth client is turned away: [%s]", got);
	if (ninth >= 0)
		close(ninth);
	for (int i = 0; i < n_more; ++i)
		close(more[i]);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();
	int again = client();
	CHECK(again >= 0 && pump(again, "Type help for the command list.\n"), "slots freed by hang-ups are reused");
	if (again >= 0)
		close(again);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();

	/* -- a full buffer with no newline: its terminator stays inside the client (review P1) --
	 * a is in slot 0; c lands in slot 1, right after a's line buffer.  An off-by-one
	 * terminator cleared c's "used" flag, so the next client to connect (d) took c's
	 * slot while c was still connected and wiped its state. */
	int c = client();
	CHECK(c >= 0 && pump(c, "Type help for the command list.\n"), "slot-1 client greeted");
	static char full[4096];
	memcpy(full, "echo ", 5);
	memset(full + 5, 'y', sizeof full - 5);
	send(a, full, sizeof full, MSG_NOSIGNAL); /* exactly one buffer, no newline */
	CHECK(pump(a, "yyyy]\n"), "a full buffer without a newline is handed over as one line");
	int d = client();
	CHECK(d >= 0 && pump(d, "Type help for the command list.\n"), "a further client greeted");
	say(c, "echo c still served\n");
	CHECK(pump(c, "echo[echo c still served]\n"), "the next client's slot survives a full line: [%s]", got);
	say(d, "echo d served\n");
	CHECK(pump(d, "echo[echo d served]\n"), "the further client has its own slot: [%s]", got);
	if (c >= 0)
		close(c);
	if (d >= 0)
		close(d);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();

	/* -- a client that stops reading is dropped; the poll does not block (review P1) -- */
	int slow = socket(AF_INET, SOCK_STREAM, 0);
	int small = 4096;
	setsockopt(slow, SOL_SOCKET, SO_RCVBUF, &small, sizeof small);
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons((unsigned short)port);
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(connect(slow, (struct sockaddr *)&sa, sizeof sa) == 0, "slow client connects");
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();
	say(slow, "flood\n"); /* and never read again */
	double t0 = now_s();
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();
	double took = now_s() - t0;
	CHECK(took < 5.0, "polls return while a client stops reading (%.2f s)", took);
	say(a, "echo after flood\n");
	CHECK(pump(a, "echo[echo after flood]\n"), "other clients carry on after the stuck one: [%s]", got);
	close(slow);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();

	/* -- an application removes a network connection: the socket closes, the slot is
	 * freed, and a new connection that takes the same console handle is not removed
	 * with it (review P2) -- */
	int x = client();
	CHECK(x >= 0 && pump(x, "Type help for the command list.\n"), "client to be removed greeted");
	say(x, "bye\n");
	CHECK(closed_by_server(x), "the removed connection's socket is closed");
	CHECK(local_conn == bye_conn, "the application's own connection took the freed handle (%u, %u)", local_conn,
	      bye_conn);
	local_out[0] = '\0';
	CHECK(cellConsolePrintf(local_conn, "local alive\n") == CELL_CONSOLE_OK && strcmp(local_out, "local alive\n") == 0,
	      "the replacement keeps its console connection after the network cleanup: [%s]", local_out);
	cellConsoleConnectionRemove(local_conn);
	close(x);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();
	int more2[7], n_more2 = 0; /* every network slot but a's is free again */
	for (int i = 0; i < 7; ++i) {
		more2[n_more2] = client();
		if (more2[n_more2] >= 0 && pump(more2[n_more2], "Type help for the command list.\n"))
			++n_more2;
	}
	CHECK(n_more2 == 7, "removed connections free their network slots (got %d of 7)", n_more2);
	for (int i = 0; i < n_more2; ++i)
		close(more2[i]);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();

	/* -- a host that pauses and hangs up: another host can resume (review P2) -- */
	pid_t kid = fork();
	if (kid == 0)
		pause_child();
	int status = -1;
	double p0 = now_s();
	while (waitpid(kid, &status, WNOHANG) == 0 && now_s() - p0 < 20.0)
		cellConsolePoll(), nap();
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "pause child finished (status 0x%x)", status);
	say(a, "echo resumed\n");
	CHECK(pump(a, "echo[echo resumed]\n"), "the application runs on after the new host resumed: [%s]", got);

	close(a);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();

	printf("libcontrol_console network host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
