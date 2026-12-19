# hello-debug-rpcs3 live command file (t_79796064): the full debugger
# surface against RPCS3's GDB server, one MARK line per step.
#
#   powerpc64-ps3-elf-gdb -x samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd
#
# Run against the unstripped build/hello-debug-rpcs3 ELF while RPCS3 waits
# (scripts/ps3dk-debug-rpcs3.sh boots it and holds it at the wait marker).
# The lead's manual run uses --no-gdb; this file connects itself.
#
# Every step prints MARK <name> ... after it runs. RPCS3's server has
# measured limits (docs/debugging-rpcs3.md): stepping and resuming at an
# enabled breakpoint are unreliable, so the resume steps go through the
# measured workaround (disable the breakpoint, temporary breakpoint at a
# later line, continue). tests/debug/gdb-live-markers-check.py compares
# the log with the expected MARK names and reports which steps arrived.
set pagination off
set confirm off
set width 0

printf "MARK connect ...\n"
target remote 127.0.0.1:2345
printf "MARK connect OK\n"

# Release the pre-main wait (cmake/ps3dk-debug-wait.c): the launcher's
# marker holds the program before main until this assignment lands.
printf "MARK release-wait ...\n"
set var __ps3dk_debug_go = 1
printf "MARK release-wait OK\n"

printf "MARK break-by-name ...\n"
break accumulate
printf "MARK break-by-name OK\n"

printf "MARK continue-to-break ...\n"
continue
printf "MARK continue-to-break OK\n"

printf "MARK info-registers ...\n"
info registers
printf "MARK info-registers OK\n"

printf "MARK backtrace ...\n"
bt
printf "MARK backtrace OK\n"

printf "MARK info-locals ...\n"
info locals
printf "MARK info-locals OK\n"

printf "MARK print-local-total ...\n"
printf "MARK print-local-total OK total=%d\n", total

printf "MARK print-pointer-deref ...\n"
printf "MARK print-pointer-deref OK p->x=%d p->y=%d name=%s\n", p->x, p->y, p->name

printf "MARK x-examine ...\n"
x/16xw &total
printf "MARK x-examine OK\n"

printf "MARK watch-variable ...\n"
watch total
printf "MARK watch-variable OK\n"

printf "MARK step-over ...\n"
next
printf "MARK step-over OK\n"

printf "MARK step-into ...\n"
step
printf "MARK step-into OK\n"

printf "MARK finish ...\n"
finish
printf "MARK finish OK\n"

printf "MARK disable-and-resume ...\n"
disable 1
tbreak main.c:33
continue
printf "MARK disable-and-resume OK total=%d\n", total

printf "MARK quit ...\n"
quit