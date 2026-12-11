# ps3dk-run: the application's data (`/app_home` from the host)

Status: design, approved 2026-12-10.  Implementation follows in this order:
host-served mode, the hook's redirect layer, then the staged mode.

## Problem

An application started by the loader is a child of the loader's title.  It
cannot find its own data:

- `cellGameBootCheck` reports the loader's title (`PSDKLOADR`), so its
  content and `USRDIR` paths point into the loader's directory;
- `/app_home` is unusable (lv2 returns `0x8001003A`, not `ENOENT`);
- only `argv[0]` (the run directory) is the application's own.

An application that finds its data through the boot check or `/app_home`
therefore fails at start-up.  Mossbrook stopped with "Failed to open file for
serialization" (exit `0x900`).  The workaround, copying the data into the
loader's directory by hand, is ruled out: an application that crashes, or
exits to the XMB, would leave those files behind.  Development kits never
copied anything.  The host served `/app_home`.

## Two modes

Both modes give the application the same paths, so it runs unchanged.

| | Host-served (default) | Staged (opt-in) |
|---|---|---|
| Where the data lives | on the host, read over the network | in the run directory on the console |
| Written on the console | nothing | the run directory only |
| How to ask for it | `ps3dk-run ... --app-home <dir>` | `ps3dk-run ... --app-home <dir> --stage` |
| Allowed when | always | only while **staged data** is ON on the loader screen (R1) |
| Read speed | network (gigabit link) | disk |
| Use it for | most runs | applications that stream heavily while measuring, or that hand file paths to system modules (see Limits) |

### Host-served

`ps3dk-run` serves the host directory, read-only, to the running application.
The hook opens one more connection to the host's callback port: a file
connection, authenticated under the run key with its own direction bytes
(`'F'` hook to host, `'f'` host to hook).  The requests are:

| Request | Reply |
|---|---|
| `FS_OPEN` path | handle, size, type, or an error |
| `FS_READ` handle, offset, length (at most 1 MiB) | the bytes (fewer at the end) |
| `FS_STAT` path | type, size, time, or an error |
| `FS_LIST` path | names, types and sizes |
| `FS_CLOSE` handle | done |

Paths are relative to the served directory and are checked with the same
rules as `--file` paths (no `..`, no absolute paths).  The host never follows
a link that leaves the served directory.  Writes are refused: an application
that writes under `/app_home` gets `EROFS`.  On real installs a title's own
directory is not meant to be written to either.

### Staged

With `--stage`, the host sends the directory with the run, into
`runs/<run id>/app_home/`, and the hook points the same paths there.  The
loader accepts a staged run (a `HEADER_ST` frame) only while **staged data**
is ON.  The switch is R1 on the loader screen, off by default.  Like the file
service it is kept across hook relaunches and reset by a cold start from the
XMB.  Only the loader screen changes it; the host cannot.

The limits for a staged run are higher than for `--file`: 16384 files,
1 GiB per file and 4 GiB per run, and the whole file table (paths, sizes and
hashes) must fit in one 1 MiB frame.  At typical path lengths that is several
thousand files.  Mossbrook's 1725 files take about 280 KB.

Uploading the same data again is avoided.  The run header carries the size
and SHA-256 of every file.  When a staged run's files have been verified, the
loader writes a manifest beside its `app_home/`: each file's path, size,
SHA-256 and modification time.  When the loader comes back from that run it
keeps `app_home/` and the manifest in `stage-keep/`, outside `runs/`.  The
next staged run's header is compared with the manifest.  A file is reused
when its path, size and SHA-256 match and the kept copy's size and
modification time are still the ones recorded, so a file the application
changed is sent again.  The console does not hash anything again.  The loader
answers the header with `NEED`, a bitmap of the files the host must send.  It
then moves the reused files in and deletes `stage-keep/`.  So at most one
run's data stays on the console between runs.  Turning staged data OFF, or a
cold start, deletes it at once.

## The redirect (in the hook)

The hook is linked into every loader build, and the injection already
controls the link.  It adds `-Wl,--wrap=<name>` for the calls below.  With no
`--app-home` (or outside a loader run), every wrapper passes straight
through.  This keeps the same SELF working from the XMB.

- **The game's content paths:** `cellGameBootCheck`, `cellGameDataCheck` and
  `cellGameContentPermit` report the served root.  The content path is
  `/app_home` and the `USRDIR` path is `/app_home`, matching an installed
  title whose files sit directly in `USRDIR`.
- **Files under `/app_home/`:** the `cellFs*` calls (`Open`, `Read`, `Lseek`,
  `Close`, `Fstat`, `Stat`, `Opendir`, `Readdir`, `Closedir`), and our C
  library's file entries: `__librt_open_r`, `_read_r`, `_close_r`,
  `_lseek_r`, `_lseek64_r`, `_fstat_r`, `_fstat64_r`, `_stat_r`,
  `_stat64_r` and the directory entries (`opendir`, `readdir`, `readdir_r`,
  `closedir`, `rewinddir`, `seekdir`, `telldir`).  The C runtime stores
  their addresses in libsysbase's system-call table (`crt1.c`, constructor
  84), so wrapping those names covers `fopen`, `open`, `stat` and
  `opendir`.  The `sysLv2Fs*` calls below them are inline system calls and
  cannot be wrapped, nor need to be.  Host-served files get descriptors 0x7000 and up (below 32768,
  because newlib keeps a stream's descriptor in a `short`; lv2 hands out only
  small ones), and every other path goes to lv2 unchanged.  In staged mode the
  wrappers only rewrite the path prefix to the run's `app_home/`, and
  `cellGameContentPermit` reports that directory itself rather than
  `/app_home`.  Paths a game builds from the boot check are then real paths,
  which system modules can open too.  The hook recognises a staged run by the
  directory `runs/<run id>/app_home` existing.  It then makes no file
  connection.

## Measuring the cost

Profiling runs must tell network waits from GPU time:

- the hook times every host-served read.  At exit it sends per-file totals
  and the slowest reads, and `ps3dk-run` writes them to `run.log`;
- when the application links the profiler, each read is also a profiler
  scope named `app_home read`, so a capture shows the waits on the timeline.

## Limits

- **A system module that opens a file by itself** does not go through the
  wrappers.  An example is a decoder that is handed a path rather than
  memory.  In host-served mode such a path fails.  Pass the data in memory,
  or use the staged mode, where the path exists on disk.
- **The host must stay connected.**  If the file connection drops, reads fail
  with `EIO`.
- **Read-only when host-served.**  Save data goes through the save-data
  utility as usual.  A staged copy is ordinary files, so writes there succeed.
  They change the files' modification times, and those files are sent again
  on the next staged run.

## Tests

- Host: path checks, protocol framing, the server against a directory tree
  (including links that point outside it), streamed SHA-256 against the
  one-shot digest at every split, and the staged directory walk (sorting,
  hashing, refused names).
- Console: a hooked sample that reads its content through the boot-check path,
  `/app_home` (`cellFs` and `fopen`) and a directory listing, in both modes,
  checking every byte; one run per mode with a crash in the middle, to show
  that nothing is left in the loader's directory.
- Mossbrook A/B profiling runs with no manual copy.
