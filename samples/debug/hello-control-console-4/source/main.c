/* hello-control-console-4: the TCP console server.  The application starts the
 * server, then plays the host itself: it connects to its own server over the
 * loopback address, sends commands and reads the replies while its frame loop
 * keeps calling cellConsolePoll.  From a PC, connect to the console's port 1713
 * the same way (for example "nc <ps3-address> 1713").  Prints CTLCON4_OK when
 * every step checks out. */
#include <cell/control_console.h>
#include <cell/console/plugins/variable_tracker.h>

#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/timer.h>

#define PORT 1713

static int failures;
#define EXPECT(cond, what)                                                                                             \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("CTLCON4 FAIL: %s\n", what);                                                                        \
		}                                                                                                              \
	} while (0)

static char got[4096];
static size_t got_len;

/* One frame of the game loop: poll the console, then read whatever the
 * server sent back to our own client socket. */
static void frame(int fd)
{
	cellConsolePoll();
	for (;;) {
		fd_set set;
		struct timeval zero = {0, 0};
		FD_ZERO(&set);
		FD_SET(fd, &set);
		if (socketselect(fd + 1, &set, NULL, NULL, &zero) <= 0)
			break;
		int n = (int)recv(fd, got + got_len, sizeof got - 1 - got_len, 0);
		if (n <= 0)
			break;
		got_len += (size_t)n;
		got[got_len] = '\0';
	}
	sys_timer_usleep(2000);
}

/* Run frames until `want` has arrived (at most 500 frames, about a second). */
static int until(int fd, const char *want)
{
	for (int i = 0; i < 500; ++i) {
		frame(fd);
		if (strstr(got, want))
			return 1;
	}
	return 0;
}

static void send_line(int fd, const char *line)
{
	got_len = 0;
	got[0] = '\0';
	printf("  host> %s", line);
	send(fd, line, strlen(line), 0);
}

static CellConsoleInputProcessorResult hello_command(unsigned int conn, const char *line, void *priv, int cont)
{
	(void)priv, (void)cont, (void)line;
	cellConsolePrintf(conn, "hello from the PS3\n");
	return CELL_CONSOLE_INPUT_PROCESSED;
}

static int32_t lives = 3;

int main(void)
{
	printf("CTLCON4 start\n");
	EXPECT(cellConsoleInit() == CELL_CONSOLE_OK, "Init");
	EXPECT(cellConsoleNetworkServerInit(PORT) == CELL_CONSOLE_OK, "NetworkServerInit");
	cellConsoleInputProcessorAdd("hello", "Say hello", "hello", NULL, hello_command);
	cellConsoleVariableAddInt32(cellConsoleVariableAddGroup("game"), "lives", "Lives left", &lives);

	/* the "host": a client socket to our own server */
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof addr);
	addr.sin_family = AF_INET;
	addr.sin_port = htons(PORT);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT(fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0, "connect to our own server");

	EXPECT(until(fd, "Type help for the command list.\n"), "greeting over TCP");
	EXPECT(strncmp(got, "<NEW_CONSOLE_CONNECTION>\n", 25) == 0, "the new-connection marker comes first");
	send_line(fd, "hello\n");
	EXPECT(until(fd, "hello from the PS3\n"), "an application command over TCP");
	send_line(fd, "set lives 7\n");
	for (int i = 0; i < 20; ++i)
		frame(fd);
	EXPECT(lives == 7, "set over TCP changed the variable");
	send_line(fd, "print lives\n");
	EXPECT(until(fd, "(int32) lives: 7 (0x00000007)\n"), "print over TCP");
	send_line(fd, "frobnicate\n");
	EXPECT(until(fd, "Unrecognized command\n"), "an unknown command over TCP");
	printf("  console> last reply: %s", got);

	socketclose(fd);
	for (int i = 0; i < 20; ++i) /* the server drops the closed client */
		cellConsolePoll(), sys_timer_usleep(2000);

	if (failures == 0)
		printf("CTLCON4_OK\n");
	else
		printf("CTLCON4_FAILED %d\n", failures);
	return failures ? 1 : 0;
}
