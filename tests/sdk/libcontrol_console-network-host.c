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
#include <string.h>
#include <sys/socket.h>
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

static CellConsoleInputProcessorResult echo_proc(unsigned int conn, const char *in, void *priv, int cont)
{
	(void)priv, (void)cont;
	cellConsolePrintf(conn, "echo[%s]\n", in);
	return CELL_CONSOLE_INPUT_PROCESSED;
}

int main(void)
{
	port = 40000 + (int)(getpid() % 20000);
	CHECK(cellConsoleNetworkInitialize() == ERR(CELL_CONSOLE_NOT_INITIALIZED), "NetworkInitialize before init");
	CHECK(cellConsoleNetworkServerInit(port) == ERR(CELL_CONSOLE_NOT_INITIALIZED), "ServerInit before init");
	CHECK(cellConsoleInit() == CELL_CONSOLE_OK, "init");
	CHECK(cellConsoleNetworkServerInit(70000) == ERR(CELL_CONSOLE_EINVAL), "port out of range");
	CHECK(cellConsoleNetworkInitialize() == CELL_CONSOLE_OK, "NetworkInitialize");
	CHECK(cellConsoleNetworkInitialize() == CELL_CONSOLE_OK, "NetworkInitialize twice");
	CHECK(cellConsoleNetworkServerInit(port) == CELL_CONSOLE_OK, "ServerInit on %d", port);
	CHECK(cellConsoleNetworkServerInit(port) == CELL_CONSOLE_OK, "ServerInit again while listening");
	cellConsoleInputProcessorAdd("echo", "echo the line", "echo <text>", NULL, echo_proc);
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
	close(a);
	for (int i = 0; i < 20; ++i)
		cellConsolePoll(), nap();

	printf("libcontrol_console network host: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
