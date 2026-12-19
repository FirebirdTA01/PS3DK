# hello-debug-rpcs3 live command file (t_79796064): the full debugger
# surface against RPCS3's GDB server, one MARK line per step.
#
#   powerpc64-ps3-elf-gdb -x samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd
#
# Run against the unstripped build/hello-debug-rpcs3 ELF while RPCS3 waits
# (scripts/ps3dk-debug-rpcs3.sh boots it and holds it at the wait marker).
# The lead's manual run uses --no-gdb; this file connects itself.
#
# Every step prints MARK <name> ... before it runs and a completion line
# after. RPCS3's GDB server has measured limits (docs/debugging-rpcs3.md):
# hardware watchpoints are refused ("Could not insert hardware watchpoint"),
# and on older builds stepping and resuming at an enabled breakpoint were
# unreliable. The resume steps go through the measured workaround (disable
# the breakpoint, temporary breakpoint at a later line, continue).
# tests/debug/gdb-live-markers-check.py judges the TEXT BETWEEN the marks,
# not the completion lines: a completion line proves nothing on its own
# because GDB prints it after a failed command too.
set pagination off
set confirm off
set width 0
set can-use-hw-watchpoints 0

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

# A named register list: the bare "info registers" asks for every register
# the target claims, and RPCS3's server refuses the vector registers
# ("Could not fetch register \"vscr\""), which with -x ends the session.
printf "MARK info-registers ...\n"
info registers pc lr r1 r3 cr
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

# Hardware watchpoints are refused by RPCS3's server ("Could not insert
# hardware watchpoint"); with can-use-hw-watchpoints 0 the request is
# refused cleanly here instead, and the session continues. The checker
# counts this step as NOT supported, never as a success.
printf "MARK watch-variable ...\n"
watch total
printf "MARK watch-variable %s\n", $_anyway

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