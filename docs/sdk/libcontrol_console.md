# libcontrol_console

The control console gives an application a small command line that a host can
drive: type commands, change settings, pause and step the application, and read
what it prints.  Header `<cell/control_console.h>`; link with
`-lcontrol_console_ppu` (ILP32 and LP64 archives).

## Available now (batches 1 to 4)

| Area | Functions |
|---|---|
| Lifecycle | `cellConsoleInit`, `cellConsoleInitWithAllocator`, `cellConsoleInitialized`, `cellConsoleGetCompatibility`, `cellConsoleMemalign`, `cellConsoleFree` |
| Connections and output | `cellConsoleConnectionAdd`, `cellConsoleConnectionRemove`, `cellConsolePrintf`, `cellConsoleFlush` |
| Input | `cellConsolePoll`, `cellConsoleProcessBatch` |
| Commands and tasks | `cellConsoleInputProcessorAdd`, `cellConsoleInputProcessorRemove`, `cellConsoleRecurringTaskAdd`, `cellConsoleRecurringTaskRemove` |
| Variables (`<cell/console/plugins/variable_tracker.h>`) | `cellConsoleVariableAddGroup`, `cellConsoleVariableAddGroupWithNamespace`, `cellConsoleVariableRemoveGroup`, `cellConsoleVariableAdd<Type>` and `cellConsoleVariableAddValidated<Type>` for Int8, UInt8, Int16, UInt16, Int32, UInt32, Int64, UInt64, Float, Double, Bool and String, `cellConsoleVariableRemove`, `cellConsoleVariableValidateNumeric` |
| Performance data (`<cell/console/plugins/performance_data.h>`) | `cellConsolePerfDataSetColumns`, `cellConsolePerfDataSetColumnList`, `cellConsolePerfDataSetGroups`, `cellConsolePerfDataSetGroupList`, `cellConsolePerfDataSetGroupMap`, `cellConsolePerfDataSetGroupMapList`, `cellConsolePerfDataSetValues`, `cellConsolePerfDataSetValueList`, `cellConsolePerfDataSetValueByName`, `cellConsolePerfDataSetValueByIndex`, `cellConsolePerfDataIncrementDataCounter`, `cellConsolePerfDataFree` |
| TCP server | `cellConsoleNetworkInitialize`, `cellConsoleNetworkServerInit` |
| Screenshots (`<cell/console/plugins/screen_shot.h>`) | `cellConsoleScreenShotPluginInit`, `cellConsoleScreenShot` |

Not yet available: the DECI3 server (`cellConsoleDeci3ServerInit`).  It
follows in a later batch.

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
| `_dump_commands [f] [r]` | for tools: `<COMMAND_DUMP_START>`, one `keyword<f>description<f>usage<r>` record per command (`f` defaults to TAB, `r` to a newline; with another `r` a newline follows the last record), then `<COMMAND_DUMP_END>` |
| `_compatibility 0xNNNNNNNN` | record the level, at least `0x10000000`, that the host asks for on its connection (reply `Compatibility set to 0x...`); read it with `cellConsoleGetCompatibility(connection)` |
| `pause` | hold the application inside `cellConsolePoll` (which keeps serving the connections) until `resume` or `step` |
| `step` | let the application run until its next `cellConsolePoll`, then pause again |
| `resume` | let a paused application run on |

**`cellConsoleProcessBatch(conn, text, len)`** runs each non-blank line of
`text` as if it came from `conn` and returns how many lines ran.  A NUL ends the
batch early; the last line needs no newline.

A line that no command takes gets the reply `Unrecognized command`.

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

## Variables

```c
#include <cell/console/plugins/variable_tracker.h>

static int32_t lives = 3;
static char player[16] = "Player";
static CellConsoleVariableValidateNumericParam level_range = {{.i32 = 1}, {.i32 = 10}, {.i32 = 0}};
static int32_t level = 1;

unsigned int game = cellConsoleVariableAddGroup("game");
cellConsoleVariableAddInt32(game, "lives", "Lives left", &lives);
cellConsoleVariableAddString(game, "player", "Player name", player, sizeof player);
cellConsoleVariableAddValidatedInt32(game, "level", "1..10", &level, cellConsoleVariableValidateNumeric, &level_range);
```

The console reads and writes the variables' own storage from the thread that
calls `cellConsolePoll`.  Groups get ids 1, 2, ... (a repeated name makes a new
group); group 0 is the always-present `(uncategorized)` group.  A group made
with `cellConsoleVariableAddGroupWithNamespace(name, ns)` names its variables
`ns.name`, and they are found only by that full name.  Variables get ids 1, 2,
...; a repeated name is allowed (`set` changes the first).  Up to 1024
variables and 128 groups (including the uncategorized one); names up to 128
characters, descriptions up to 512.

Host commands:

| Command | Effect |
|---|---|
| `print [name]` | every group in creation order, the uncategorized group first: a `GROUP <name>` line, a line of 20 dashes, one line per variable (`(int32) lives: 3 (0x00000003)`, `(float) gravity: 9.800000`, `(bool) god_mode: false`, `(string) player: len=6.16 'Player'`, where `len=` gives length and capacity), and a blank line.  With a name, only the variable with that full name or the variables of the group with that name are listed (group headings still print). |
| `set <name> <value>` | silent on success.  Integers: decimal or `0x` hexadecimal, with a sign for signed types only, in range for the type; booleans: `true`, `false`, `1`, `0` (any case); floats and doubles: C notation; strings: the rest of the line, which must fit the buffer with its NUL.  Errors: `Invalid <type> value`, `String value too large for capacity <n>`, `Unknown variable '<name>'`, `Usage: set <var> value`, and `Illegal <type> value` when a validator refuses. |
| `_dump_variables` | for tools: `<VARIABLE_DUMP_START>`, one `<group>\t<name>\t\t<type>\t\t<value>` line per variable (types `int8 uint8 int16 uint16 int uint int64 uint64 float double bool string`), then `<VARIABLE_DUMP_END>`. |

**Validators.**  A validated variable's validator is called with the variable's
type, the parsed new value, the variable's address and the private data, before
anything is stored; returning 0 refuses the value.  For strings the value is
`pc`, the new text.  `cellConsoleVariableValidateNumeric` is a ready-made
validator whose private data is a `CellConsoleVariableValidateNumericParam`
holding `m_min`, `m_max` and `m_multiple` in the variable's own type: it accepts
values in `[m_min, m_max]` that are whole multiples of `m_multiple` (0 means
any; for float and double the multiple test is exact, not rounded).  It returns 0 for strings and for a NULL parameter block.

**Removing.**  `cellConsoleVariableRemove(address)` stops tracking the variable
stored there and returns the number of variables still tracked (or
`CELL_CONSOLE_EINVAL` for an address that is not tracked).
`cellConsoleVariableRemoveGroup(id)` removes a group only once its variables are
gone.  A variable removed from a callback while the console is listing or
setting it is not touched again.

## Performance data

```c
#include <cell/console/plugins/performance_data.h>

unsigned int frame = cellConsolePerfDataSetColumns("frame", CELL_CONSOLE_PERF_TYPE_UINT32, 3,
                                                   "cpu_us", "gpu_us", "draws");
cellConsolePerfDataSetGroups(frame, 2, "time", "count");
cellConsolePerfDataSetGroupMap(frame, 0, 0, 1);      /* group index per column */

for (;;) {                                          /* the frame loop */
	cellConsolePerfDataSetValues(frame, cpu_us, gpu_us, draws);
	cellConsolePerfDataIncrementDataCounter(frame);  /* publish this frame's numbers */
	cellConsolePoll();
}
```

A data set has a name, a value type (`CELL_CONSOLE_PERF_TYPE_UINT32`, `_UINT64`
or `_DOUBLE`; pass values of exactly that type to the variadic setters) and up to
4096 columns, optionally sorted into named groups.  Set values with
`cellConsolePerfDataSetValues` (one per column), `SetValueList` (an array of
the column type), `SetValueByIndex` or `SetValueByName`;
`cellConsolePerfDataIncrementDataCounter` publishes a copy of the values set so
far, and that copy is what hosts read until the next increment.  Handles are
small numbers that are never reused; `cellConsolePerfDataFree` removes a set.
Names may not be empty or contain a comma.

The first data set adds these host commands (listed before the built-ins);
replies are comma-separated lines:

| Command | Reply |
|---|---|
| `perf_data_set_list` | `PERF_DATA_SETS,<count>,<name>,...` |
| `perf_data_set <name>` | `PERF_DATA_SET OK`, or `PERF_DATA_SET BAD` for an unknown name; chooses the current set (the first set until then) |
| `perf_list` | `PERF_LIST,<uint32\|uint64\|double>,<count>,<column>,...` for the current set |
| `perf_group_list` | `PERF_GROUP_LIST,<count>,<group>,...` then `PERF_GROUP_MAP,<columns>,<index>,...` |
| `perf_data <column>,<column>,...` | `PERF_DATA,<value>,...` from the published sample (doubles as `%f`); `PERF_DATA,` when a name is unknown, `PERF_DATA` with no names |

## TCP server

```c
cellConsoleInit();
cellConsoleNetworkServerInit(CELL_CONSOLE_DEFAULT_NETWORK_PORT);   /* 1713 */
for (;;) {
	cellConsolePoll();   /* accepts clients, runs their lines, drops those that hang up */
	...
}
```

Link with `-lnet_stub -lsysmodule_stub` as well as `-lcontrol_console_ppu`.
`cellConsoleNetworkServerInit(port)` starts the network if needed (it loads the
network module and initializes it, and does not wait for an IP address),
listens on `port` (0 or less means 1713) and returns `CELL_CONSOLE_IO_ERROR` if
the port cannot be bound; a second call while listening does nothing.

Each client that connects (for example `nc <ps3-address> 1713` from a PC) becomes
an ordinary console connection: it gets the `<NEW_CONSOLE_CONNECTION>` line and
the greeting, its lines are run as commands, and replies go back over the
socket as they are written.  Lines end in a newline (a carriage return before it
is dropped); a line longer than 4095 bytes is handed over in pieces.  Up to 8
clients at once; a ninth is told `Too many console connections` and closed.
`cellConsolePoll` never waits on the network: it reads only sockets that already
have data.

## Screenshots

`cellConsoleScreenShot(file, x, y, width, height)` saves a region of the GL
frame buffer as an uncompressed 32-bit `.tga` (BGRA, bottom row first, an
18-byte header with the origin fields 0).  It reads through `glReadPixels`, so
the application must link a GL library (PSGL); without one it returns
`CELL_CONSOLE_IO_ERROR` and writes nothing.  Call it after drawing and before
`psglSwap`.  It works without `cellConsoleInit`.  A NULL or empty file name, or
a width or height above 65535, is refused with `CELL_CONSOLE_EINVAL`; a file
that cannot be written gives `CELL_CONSOLE_IO_ERROR`; a width or height of 0
writes a header-only file.

`cellConsoleScreenShotPluginInit()` (after `cellConsoleInit`; later calls do
nothing) adds the `screenshot <file.tga> <width> <height>` command, which saves
the region from (0, 0) and replies `Saving (0,0)-(W-1,H-1) to file <file>`.
Missing or non-numeric sizes give its usage line.  The capture happens inside
`cellConsolePoll`, so poll after drawing and before the swap to get a finished
frame.

**When to use it:** captures for bug reports, or automated image checks
driven from a host.  **When to leave it off:** retail builds, and any
application without PSGL (the command would only report an error).  **Cost:**
one `glReadPixels` per row (it waits for the GPU) and a row buffer of
width x 4 bytes, only while a capture runs; nothing otherwise.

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
- `samples/debug/hello-control-console-2`: game settings as variables in two
  groups (one namespaced), changed with `set`, refused by a validator and the
  numeric validator, dumped for tools; prints `CTLCON2_OK`.  Run on the console.
- `samples/debug/hello-control-console-3`: a game loop publishing frame and
  memory tables that a scripted host lists and reads; also the framed
  `_dump_commands` and `_compatibility`; prints `CTLCON3_OK`.  Run on the console.
- `samples/debug/hello-control-console-4`: starts the TCP server and connects to
  it over the loopback address as its own host, sending commands and reading the
  replies; prints `CTLCON4_OK`.
- `samples/debug/hello-control-console-5`: the screenshot plugin with PSGL:
  clears the screen to a known colour, saves a region with
  `cellConsoleScreenShot` and another through the `screenshot` command, then
  reads both files back and checks the header and every pixel; prints
  `CTLCON5_OK`.  Run on the console.
- `tests/sdk/libcontrol_console-test.sh`: the host tests (133 core, 129
  variable, 84 performance-data, 41 network and 33 screenshot checks, the
  network ones with real TCP clients on 127.0.0.1, built with AddressSanitizer
  and UBSan when the compiler has them) and @CONTROLS@ controls,
  each breaking one behaviour of the library, which the test must catch; with
  `PS3DEV` set, also the installed archives' symbols and C11/C++17 callers.
