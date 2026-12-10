# libcontrol_console

The control console gives an application a small command line that a host can
drive: type commands, change settings, pause and step the application, and read
what it prints.  Header `<cell/control_console.h>`; link with
`-lcontrol_console_ppu` (ILP32 and LP64 archives).

## Batch 1 (this release)

| Area | Functions |
|---|---|
| Lifecycle | `cellConsoleInit`, `cellConsoleInitWithAllocator`, `cellConsoleInitialized`, `cellConsoleGetCompatibility`, `cellConsoleMemalign`, `cellConsoleFree` |
| Connections and output | `cellConsoleConnectionAdd`, `cellConsoleConnectionRemove`, `cellConsolePrintf`, `cellConsoleFlush` |
| Input | `cellConsolePoll`, `cellConsoleProcessBatch` |
| Commands and tasks | `cellConsoleInputProcessorAdd`, `cellConsoleInputProcessorRemove`, `cellConsoleRecurringTaskAdd`, `cellConsoleRecurringTaskRemove` |

Not yet available: console variables (`set`, `print`, `_dump_variables` and the
`cellConsoleVariable*` calls), performance tables (`cellConsolePerfData*`), the
TCP and DECI3 servers (`cellConsoleNetworkInitialize`,
`cellConsoleNetworkServerInit`, `cellConsoleDeci3ServerInit`) and the screenshot
plugin.  They follow in later batches.

## Using it

```c
#include <cell/control_console.h>

static CellConsoleInputProcessorResult on_god(unsigned int conn, const char *line, void *game, int cont)
{
	(void)cont;
	toggle_god_mode(game);
	cellConsolePrintf(conn, "god mode toggled\n");
	return CELL_CONSOLE_INPUT_PROCESSED;
}

cellConsoleInit();
cellConsoleConnectionAdd(&link, link_write, link_read_line, link_flush);
cellConsoleInputProcessorAdd("god", "Toggle invulnerability", "god", &game, on_god);

for (;;) {          /* the frame loop */
	cellConsolePoll();
	...
}
```

A **connection** is three callbacks over whatever transport the application
has (a socket, a serial link, a file of commands):

- `write(priv, buf, len)` sends bytes;
- `readLine(priv, &buf)` hands over the next waiting line and returns its
  length, or returns 0 when nothing is waiting (the line does not need a NUL;
  a trailing `\n` or `\r\n` is removed);
- `flush(priv)` pushes buffered output out (may be NULL).

Up to 16 connections; handles start at 0 and a removed handle is reused.  A new
connection gets the line `<NEW_CONSOLE_CONNECTION>` (hosts watch for it) and a
short greeting, each flushed.

**`cellConsolePoll`** reads every waiting line on every connection and runs it,
flushes each connection once, then runs every recurring task once.  Call it once
per frame.  `cellConsolePrintf` writes once to a connection and does not flush;
`cellConsoleFlush` does.

**Commands.**  A line is matched on its first word.  Input processors registered
with `cellConsoleInputProcessorAdd` are tried in registration order and receive
the whole line (leading blanks removed).  A processor returns:

- `CELL_CONSOLE_INPUT_PROCESSED`: done;
- `CELL_CONSOLE_NEED_NEXT_INPUT`: the connection's next line, whatever it is,
  goes to this processor with `iContinuation` = 1 (for multi-line input);
- `CELL_CONSOLE_INPUT_NOT_PROCESSED`: the line is offered to the next processor
  with the same keyword, and is reported as unknown if nobody takes it.

Built-in commands:

| Command | Effect |
|---|---|
| `help [command]` | list the commands (application commands first), or show one command's usage |
| `_dump_commands` | one `keyword<TAB>description<TAB>usage` line per command, for tools |
| `_compatibility <level>` | record the level the host asks for on its connection; read it with `cellConsoleGetCompatibility(connection)` |
| `pause` | hold the application inside `cellConsolePoll` (which keeps serving the connections) until `resume` or `step` |
| `step` | let the application run until its next `cellConsolePoll`, then pause again |
| `resume` | let a paused application run on |

**`cellConsoleProcessBatch(conn, text, len)`** runs each non-blank line of
`text` as if it came from `conn` and returns how many lines ran.  A NUL ends the
batch early; the last line needs no newline.

**Recurring tasks** run once per `cellConsolePoll`, in registration order.  A
task may remove itself.  The period argument is recorded but does not change
how often a task runs.

**Memory.**  `cellConsoleInitWithAllocator` routes every allocation (and
`cellConsoleMemalign` / `cellConsoleFree`) through the application's functions;
give both or neither.  `cellConsoleInit` uses the C library.  Registrations copy
their strings; removing everything frees everything.

**Changing the console from a callback.**  Any callback (a connection's
write, read-line or flush, a command, a recurring task) may add or remove
connections, commands and tasks.  A command or task removed during a walk is
not called again and is freed when the walk ends.  When a command removes its
own connection, nothing more runs for that connection: the rest of a batch is
dropped, a requested continuation is not kept, and output for it is discarded,
even if a new connection takes the same handle.

**Threads.**  Use the console from one thread, normally the frame loop's.

## Results

| Code | Value | Meaning |
|---|---|---|
| `CELL_CONSOLE_OK` | 0 | success |
| `CELL_CONSOLE_NOT_INITIALIZED` | -1 | called before `cellConsoleInit` |
| `CELL_CONSOLE_EINVAL` | -2 | bad argument, unknown handle, or nothing matching to remove |
| `CELL_CONSOLE_ENOMEM` | -3 | allocation failed, or all 16 connections are in use |
| `CELL_CONSOLE_IO_ERROR` | -4 | the transport failed (used by the servers in a later batch) |

The functions return `unsigned int`; compare results with `==`.

## Sample and tests

- `samples/debug/hello-control-console`: a connection on the TTY with scripted
  input, an application command, a recurring task, a batch; prints
  `CTLCON1_OK`.  Run on the console.
- `tests/sdk/libcontrol_console-test.sh`: the host test (128 checks, built
  with AddressSanitizer and UBSan when the compiler has them) and 18 controls,
  each breaking one behaviour of the library, which the test must catch; with
  `PS3DEV` set, also the installed archives' symbols and C11/C++17 callers.
