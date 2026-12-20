# Debugging PPU programs in RPCS3

RPCS3 contains a GDB remote server. The SDK's PPU GDB (`powerpc64-ps3-elf-gdb`,
GDB 14.2) attaches to it, so a program can be stopped and inspected on the desktop
without a console. Stepping is limited by the emulator, as described below.

## One step

Add one line after `ps3_add_self()`:

```cmake
ps3_add_self(my_app)
ps3_add_debug_rpcs3(my_app)                 # stops at main
# ps3_add_debug_rpcs3(my_app BREAK update)  # or at another function
```

Point the launcher at RPCS3 once (Windows: `setx PS3DK_RPCS3 C:\path\to\rpcs3.exe`,
Linux: `export PS3DK_RPCS3=/path/to/rpcs3`), then:

```sh
cmake --build build --target debug-my_app
```

This builds the program, boots its `.fake.self` in RPCS3 and starts GDB on the
generated `build/my_app.gdbinit`, which:

- loads the **unstripped** executable from the build directory (the `.elf`
  next to the SELF is stripped and has no symbols),
- connects to RPCS3's GDB server (`127.0.0.1:2345` by default; change it with
  `ps3_add_debug_rpcs3(my_app GDB_SERVER address:port)`),
- releases the pre-main wait by setting `__ps3dk_debug_go`,
- sets the breakpoint.

If GDB attaches very early, the first frame may appear as
`0x0000000000000000 in ?? ()` until you continue to the breakpoint.

From there: `continue`, `bt`, `info locals`, `print`, `x/4wx &var`.
Before continuing from a breakpoint, disable or delete that breakpoint; see
the workaround below.
`samples/debug/hello-debug-rpcs3` is a small program to try this on.

## What the launcher changes, and what it does not

RPCS3 is started with a per-run copy of its own configuration in which exactly
two settings differ:

| Setting | Debug run | Why |
|---|---|---|
| `PPU Decoder` | `Interpreter (static)` | RPCS3 ignores breakpoints under the LLVM recompiler (it acknowledges them and runs on). |
| `GDB Server` | the requested address | where GDB connects |

The copy lives in the temporary directory and is deleted afterwards. Your RPCS3
configuration is never written. The interpreter is much slower than the
recompiler, so debug runs are slower than normal runs.

RPCS3 starts a command-line-booted program immediately, even with its auto-start
setting disabled. The launcher uses `--no-gui` and creates `ps3dk-debug-wait`
beside the SELF before boot. The CMake helper adds a constructor that detects
this marker through `/app_home` and waits for GDB, for up to 120 seconds. The
generated command file releases that wait. Without the marker, the constructor
returns immediately, including during normal runs on hardware.

RPCS3 can start listening before the guest starts. For command files that set
`__ps3dk_debug_go`, the launcher waits for RPCS3 to log the guest's
`sys_fs_stat` lookup of `/app_home/ps3dk-debug-wait` before attaching or
announcing readiness. If the launcher times out after the server starts,
check that the SELF includes the helper and that RPCS3 logs `sys_fs` warnings.

A hard kill (such as closing the launcher terminal or `kill -9`) can leave the
marker behind. A later plain run of that SELF from the same build directory
then waits up to 120 seconds before main too. If no debug session is running,
remove `ps3dk-debug-wait` from that directory before running normally.

The launcher removes its marker when the session ends or startup fails. It
refuses to overwrite an existing marker, so two sessions cannot own the same
SELF directory. After a forced termination that prevented cleanup, remove a
stale marker only after confirming its debug session has ended.

## Limits of RPCS3's GDB server

Measured with RPCS3 v0.0.42-19958 (54014a7d) and v0.0.43-20572 (e61d5eaf),
interpreter mode, and GDB 14.2:

- **No detach.** When the launcher starts GDB, it closes its RPCS3 process after
  GDB exits. For an external GDB (`-NoGdb` / `--no-gdb`), press Ctrl-C in the
  launcher terminal to end the session; there is no RPCS3 window to close.
- **Software breakpoints only.** No hardware breakpoints or watchpoints, and no
  breakpoint conditions evaluated by the server (GDB-side conditions work).
  A `watch` is accepted ("Hardware watchpoint 2") but cannot be inserted, and
  from then on every resume in the session fails with "Could not insert
  hardware watchpoint"; delete it again or never create it.
  `set can-use-hw-watchpoints 0` does not make GDB refuse the request: it sets
  a software watchpoint instead ("Watchpoint 2"), which was not measured.
- **PPU threads only.** SPU threads are not listed or debuggable.
- **Stepping and resuming at an enabled breakpoint are unreliable on older
  builds.** Measured on RPCS3 v0.0.42-19958 (54014a7d): `next`, `finish`, and
  `continue` repeatedly stopped at the same PC in both ABIs, and the earlier
  `stepi` measurement also failed to advance; disabling the breakpoint before
  `next` did not make stepping usable. On RPCS3 v0.0.43-20572 (e61d5eaf) all
  three work in both ABIs, one run each: `next` goes 28 -> 29, `step` to 30,
  `finish` returns to main.c:39 with "Value returned is 3". State both versions
  when reporting; do not generalise the older limit to current builds.

The measured workaround is to disable or delete the breakpoint at the current
PC, set a temporary breakpoint at a later source location, and use `continue`:

```gdb
disable 1
tbreak main.c:33
continue
info locals
```

For the sample, line 33 is the return from `accumulate`; `sum` is now 3 on the
first call. Re-enable breakpoint 1 after leaving its address if you want to
inspect a later call. Temporary breakpoints delete themselves when hit.
This flow was checked on both ABIs through totals 3, 73, and 1173. It does not
substitute for a working single-step implementation. RPCS3's
[`cmd_vcont` implementation](https://github.com/RPCS3/rpcs3/blob/54014a7d/rpcs3/Emu/GDB.cpp)
handles the `s` request with `dbg_step`; the recorded failures remain an emulator
compatibility limit, not a claim that its precise cause has been fixed.

## GDB on another host

If GDB runs elsewhere (for example a Linux GDB inside WSL), start RPCS3 only:

```powershell
scripts\ps3dk-debug-rpcs3.ps1 -Self build\my_app.fake.self -GdbInit build\my_app.gdbinit -NoGdb
```

Leave the launcher terminal open. In a separate terminal, attach with
`powerpc64-ps3-elf-gdb -x build/my_app.gdbinit`. RPCS3 listens on
`127.0.0.1` by default, which a WSL2 GDB in NAT mode cannot reach; give RPCS3 an
address the other host can reach with `GDB_SERVER` / `-GdbServer`, and only on a
network you trust (the GDB protocol has no authentication).

While the guest is running, press Ctrl-C in the **GDB terminal** to interrupt
execution. With Windows GDB 14.2 and RPCS3 0.0.43 this produced a `SIGTRAP`
stop on both ILP32 and LP64. Use `bt` to inspect the stack and `continue`
to resume. Pressing Ctrl-C in the **launcher terminal** ends the external
session, closes RPCS3 and removes the marker and temporary configuration.
If RPCS3 exits on its own, the launcher returns its exit status.

When using WSL GDB with a Windows-generated command file, copy the `.gdbinit`
and change its `file` path from `C:/...` to `/mnt/c/...`, and its `target remote`
address to the Windows host address. Add `set substitute-path C:/ /mnt/c/` so
GDB can find the Windows-built application's source. Keep the release-wait
assignment and breakpoint commands in that copy. A Windows path is not a
Linux filesystem path.

The original acceptance run used a locally built Linux GDB 14.2. A separate
Windows CI build of GDB 14.2 passed the sample's 15-step check on both ABIs.
These runs leave the released Linux package unverified. The sample exercises
source breakpoints and stepping. General function calls and compact PS3 `.opd`
descriptor handling remain separate toolchain work.

The shipped Linux GDB is built without Python integration (`--without-python`):
its expression evaluator needs GMP and MPFR, but nothing we ship needs GDB's
Python, and linking the build host's libpython would tie the shipped binary to
that host's soname exactly (the v0.39.x release gdb would not start on a distro
without libpython3.14). A GDB built with Python works the same for the command
files in this guide; the sample and the launcher need none of it.

## A host the staged GDB does not run on

The released `ps3dev-ppu` package carries one GDB build per host architecture.
On a host it does not cover (an aarch64 Linux machine, for example), the staged
`powerpc64-ps3-elf-gdb` will not execute. Build GDB 14.2 natively instead; the
source and the project's one patch live in the upstream mirror and
`patches/ppu/gdb-14.x`, and `scripts/build-ppu-toolchain.sh --only gdb` runs
the same configure the release uses. On a minimal Debian-style arm64 container
the configure needs the development headers for GMP, MPFR and readline, which
`apt-get download` plus `dpkg-deb -x` can stage without root. Two details
matter: resolve the extracted `/usr` roots to absolute paths before entering
the build directory (the globs expand relative to the current directory, so
after a `cd` they would point under `gdb-build/` and configure would miss
them), and export `CPPFLAGS`/`LDFLAGS` in the environment rather than passing
them as configure arguments (the argument form is dropped when GDB's configure
re-runs its sub-project configure steps, and the readline check then fails):

```sh
apt-get download libgmp-dev libmpfr-dev libreadline-dev
for d in libgmp-dev*.deb libmpfr-dev*.deb libreadline-dev*.deb; do
    dpkg-deb -x "$d" "extract-$d"
done
GMP=$(echo "$PWD"/extract-libgmp-dev*/usr)
MPFR=$(echo "$PWD"/extract-libmpfr-dev*/usr)
RL=$(echo "$PWD"/extract-libreadline-dev*/usr)
mkdir -p gdb-build && cd gdb-build
export CPPFLAGS="-I$RL/include" LDFLAGS="-L$RL/lib/aarch64-linux-gnu"
../gdb-14.2-src/configure \
    --prefix="$PWD/stage" --target=powerpc64-ps3-elf \
    --disable-nls --disable-werror --disable-dependency-tracking \
    --disable-sim --disable-gdbserver --without-python --with-system-readline \
    --with-gmp-include="$GMP/include/aarch64-linux-gnu" \
    --with-gmp-lib="$GMP/lib/aarch64-linux-gnu" \
    --with-mpfr-include="$MPFR/include" \
    --with-mpfr-lib="$MPFR/lib/aarch64-linux-gnu"
make -j"$(nproc)" all-gdb
```

This is the configuration the project actually runs for a host the staged GDB
does not cover: `--without-python`, so the built `gdb/gdb` carries no
`libpython` dependency of the build host. The packaged Linux GDB is built the
same way (`--without-python`), so it carries no `libpython` dependency of the
machine that built it either; a GDB built with Python works the same for the
command files in this guide.

The Windows-hosted `powerpc64-ps3-elf-gdb.exe` needs a real iconv, not GDB's
stand-in for it.  Without one, GDB cannot convert a symbol name from the host
encoding (CP1252 on Windows) to UTF-32, so every name lookup (`break main`,
`info address`) fails with `could not convert ... to UTF-32` and
`set host-charset UTF-8` is refused.  The mingw-w64 cross-build has no packaged
iconv, so `scripts/build-ppu-toolchain.sh` builds GNU libiconv 1.19.1 static
for the host triple (pinned like GMP and MPFR) and gives it to GDB with
`--with-libiconv-prefix`; `scripts/package-windows-release.sh` then checks the
shipped `.exe` carries the `libiconv_open` / `_libiconv_version` symbols
(`tests/host/gdb-iconv-check-test.sh` covers that check).  The Linux GDB does
not need this: it picks up the system iconv, and the RPCS3 GDB stub sends no
XML target description, so the Windows build's missing expat costs nothing
against RPCS3.
The two configure quirks below cost time if forgotten: GDB's
configure re-runs the sub-project configure steps and refuses when
`CPPFLAGS`/`LDFLAGS` differ between runs (delete `config.cache` and re-run
with the same environment), and the GMP/MPFR version checks read the headers
from the paths given to `--with-gmp-include` / `--with-mpfr-include`, not from
the system defaults. The built `gdb/gdb` runs with
`--data-directory=<build>/gdb/data-directory` until it is installed into a
prefix; `make install-gdb` places it under `$prefix/bin` with the data
directory under `$prefix/share/gdb`.

A headless container has no X display, and RPCS3's Qt front end refuses to
start without one even under `--no-gui`; an Xvfb from the same
`apt-get download` staging runs once its XKB data and socket directory are
present. The GDB side needs none of this: the recipe above builds and runs
GDB with no display at all.

## The live command file and its marker check

`samples/debug/hello-debug-rpcs3/live-gdb-commands.gdb` drives the whole
debugger surface against RPCS3's GDB server in one batch session: connect,
release the pre-main wait, breakpoint by name, continue to the break, a named
register list, backtrace, locals, a local and a pointer dereference, a memory
examination, step over/into/finish, and the measured
disable-and-resume workaround. Each step prints a `MARK <name>` line before it runs and a completion line
after it. `tests/debug/gdb-live-markers-check.py LOG` judges the log of one
session: every step once and in the file's order, the text GDB printed
between a step's two marks, and the values on the completion line (the wait
flag read back as 1, `total=0`, `p->x=1 p->y=2 name=first`, `total=3`). GDB
prints a completion line after a failed command too, so "OK" alone proves
nothing. Inside a step only the lines that step prints when it works are
accepted, so a diagnostic such as a signal stop fails whatever its wording.
Failure text anywhere in the log fails the session, and so does a
`gdb rc=N` line other than 0 if the caller appended GDB's exit status. On a
server where stepping does not move, `--stepping-unreliable` leaves step
over, step into and finish out of the judgement and keeps everything else.
The file sets no watchpoint, because one that cannot be inserted makes every
later resume fail. The self-check, `bash tests/debug/gdb-live-markers-test.sh`,
runs the checker on logs of real sessions in `tests/debug/fixtures/gdb-live`
(two that pass, in ILP32 and LP64, and two that failed) and on single changes
to a passing one, each of which must fail.

Two command-file details the live runs taught: the bare `info registers`
asks for every register the target claims and RPCS3 refuses the vector
registers ("Could not fetch register \"vscr\""), which with `-x` ends the
session — use a named list (`info registers pc lr r1 r3 cr`); and a `watch`
must not be left in the session, because its refused insertion poisons every
later resume.

## Write Color Buffers

Samples that 2D-blit into the colour buffer — a GCM image / scaled-surface
transfer whose destination is the frame (for example the PSL1GHT
`graphics/blitting` port and `vision/hello-ppu-camera-settings`) — show
nothing or garbage in RPCS3 unless the per-game setting **Write Color Buffers**
is enabled. Measured in t_b29e06bf: with the setting off, RPCS3 keeps the clear
only in its GPU copy of the frame and drops it when the CPU-visible 2D transfers
write into the colour buffer, so old frames are never erased (smear, trails,
striped bars). Enable it per game (`rpcs3 --config <wcb-config.yml>` or the
game's config); an emulator result is not a hardware claim.
