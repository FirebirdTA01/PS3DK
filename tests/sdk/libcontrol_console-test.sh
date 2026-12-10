#!/usr/bin/env bash
# Verify libcontrol_console batch 1 (lifecycle, connections, output, dispatch,
# built-in commands, recurring tasks, batches):
#   1. With a host C compiler: build sdk/libcontrol_console/console.c with
#      tests/sdk/libcontrol_console-host.c (-Wall -Wextra -Werror) and run it.
#   2. Controls: rebuild with each of several deliberate breakages of the
#      library and require the host test to FAIL for every one, so the checks
#      are proven to catch them.
#   3. When PS3DEV (or --ps3dev) is set: both installed archives (ILP32 and
#      LP64) define every batch 1 function, and C11 and C++17 callers compile
#      against <cell/control_console.h> for the PPU.
#
# usage: libcontrol_console-test.sh [--ps3dev DIR]
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
status=0
fail() { echo "libcontrol_console: FAIL: $*"; status=1; }
ok() { echo "libcontrol_console: ok   $*"; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

lib_src="$root/sdk/libcontrol_console/console.c"
host_src="$root/tests/sdk/libcontrol_console-host.c"

host_build() { # <library source> <output>
    "$host_cc" -std=c11 -O1 -g -Wall -Wextra -Werror -D_GNU_SOURCE $sanitize \
        -idirafter "$root/sdk/include" "$1" "$host_src" -o "$2"
}

host_cc="${CC:-cc}"
# AddressSanitizer + UBSan when the compiler has them: a use after free fails the run.
sanitize=""
if command -v "$host_cc" > /dev/null 2>&1 &&
    echo "int main(void){return 0;}" | "$host_cc" -x c -fsanitize=address,undefined -o "$work/san" - > /dev/null 2>&1; then
    sanitize="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
fi
if command -v "$host_cc" > /dev/null 2>&1; then
    if host_build "$lib_src" "$work/host" > "$work/build.log" 2>&1; then
        if ASAN_OPTIONS=detect_leaks=1 timeout 60 "$work/host" > "$work/run.log" 2>&1; then
            ok "host: $(tail -1 "$work/run.log")"
        else
            cat "$work/run.log"
            fail "host test failed"
        fi
    else
        cat "$work/build.log"
        fail "host build failed"
    fi

    # Controls: each sed expression breaks one behaviour; the test must fail.
    controls=(
        's/cc_puts(r, CC_NEW_CONNECTION_MARKER);/(void)0;/'
        's/if (cc.initialized)\n\t\treturn CELL_CONSOLE_OK;/if (0)\n\t\treturn CELL_CONSOLE_OK;/'
        's/return cc.initialized ? 1 : 0;/return 1;/'
        's/c->continuation = p;/(void)p;/'
        's/if (res == CELL_CONSOLE_INPUT_NOT_PROCESSED)/if (0)/'
        's/cc_flush(r); \/\* no-op if the connection went away \*\//(void)0;/'
        's/t->func(t->priv);/(void)t;/'
        's/++lines;/(void)0;/'
        's/cellConsoleFree(heap);/(void)heap;/'
        's/"%-\*s %s\\n", CC_KEYWORD_WIDTH, p->keyword/"%-*s  %s\\n", CC_KEYWORD_WIDTH, p->keyword/'
        's/c->compatibility = (unsigned int)level;/(void)level;/'
        's/cc.run_state = CC_PAUSED; }/cc.run_state = CC_RUNNING; }/'
        's/return CC_RESULT(CELL_CONSOLE_ENOMEM);\n}\n\nunsigned int cellConsoleConnectionRemove/return 0;\n}\n\nunsigned int cellConsoleConnectionRemove/'
        # callback lifetimes: free at once instead of deferring, forget generations, keep running a replaced batch
        's/if (cc.busy) {\n\t\t\tp->dead = 1;/if (0) {\n\t\t\tp->dead = 1;/'
        's/if (cc.busy) {\n\t\t\tt->dead = 1;/if (0) {\n\t\t\tt->dead = 1;/'
        's/c->generation = ++cc.generations\[i\];/c->generation = 0;/'
        's/while (pos < len \&\& cc_live(r)) {/while (pos < len) {/'
        's/if (res == CELL_CONSOLE_NEED_NEXT_INPUT \&\& !p->dead)/if (res == CELL_CONSOLE_NEED_NEXT_INPUT)/'
    )
    n=0
    for expr in "${controls[@]}"; do
        n=$((n + 1))
        sed -z "$expr" "$lib_src" > "$work/control$n.c"
        if cmp -s "$lib_src" "$work/control$n.c"; then
            fail "control $n did not change the library (pattern no longer matches): $expr"
            continue
        fi
        if ! host_build "$work/control$n.c" "$work/control$n" > "$work/control$n.log" 2>&1; then
            fail "control $n does not build"
            continue
        fi
        if ASAN_OPTIONS=detect_leaks=0 timeout 20 "$work/control$n" > "$work/control$n.run" 2>&1; then
            fail "control $n was NOT caught by the host test: $expr"
        else
            why=$(grep -m1 -oE 'AddressSanitizer: [a-z-]+|runtime error: [^:]*' "$work/control$n.run" || true)
            ok "control $n caught ($(grep -c '^FAIL' "$work/control$n.run") failing checks${why:+; $why})"
        fi
    done
else
    echo "libcontrol_console: no host C compiler ($host_cc): host checks skipped"
fi

if [ -n "$ps3dev" ]; then
    ppu_cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
    ppu_cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
    nm_tool="$ps3dev/ppu/bin/powerpc64-ps3-elf-nm"
    inc="$ps3dev/ps3dk/ppu/include"
    funcs="cellConsoleInit cellConsoleInitWithAllocator cellConsoleInitialized cellConsoleGetCompatibility
           cellConsoleMemalign cellConsoleFree cellConsoleConnectionAdd cellConsoleConnectionRemove cellConsolePrintf
           cellConsoleFlush cellConsolePoll cellConsoleProcessBatch cellConsoleInputProcessorAdd
           cellConsoleInputProcessorRemove cellConsoleRecurringTaskAdd cellConsoleRecurringTaskRemove"
    for lib in "$ps3dev/ps3dk/ppu/lib/libcontrol_console_ppu.a" "$ps3dev/ps3dk/ppu/lib/lp64/libcontrol_console_ppu.a"; do
        if [ ! -f "$lib" ]; then
            fail "missing $lib"
            continue
        fi
        defined=$("$nm_tool" "$lib" 2> /dev/null | awk '$2 == "T" || $2 == "D" {print $3}')
        missing=0
        for f in $funcs; do
            printf '%s\n' "$defined" | grep -qxF "$f" || printf '%s\n' "$defined" | grep -qxF ".$f" || { fail "$lib lacks $f"; missing=1; }
        done
        [ $missing -eq 0 ] && ok "$(basename "$(dirname "$lib")")/$(basename "$lib") defines all 16 functions"
    done
    cat > "$work/caller.c" << 'EOF'
#include <cell/control_console.h>
static CellConsoleInputProcessorResult proc(unsigned int c, const char *in, void *p, int cont)
{ (void)c; (void)in; (void)p; (void)cont; return CELL_CONSOLE_INPUT_PROCESSED; }
static void task(void *p) { (void)p; }
int main(void)
{
    unsigned int r = cellConsoleInit();
    r |= cellConsoleInputProcessorAdd("k", "d", "u", 0, proc);
    r |= cellConsoleRecurringTaskAdd(0, task, 1);
    r |= cellConsolePrintf(0, "%d\n", 1);
    return (int)(r | cellConsolePoll());
}
EOF
    for abi in "" "-mlp64"; do
        "$ppu_cc" -std=c11 -Wall -Wextra -Werror $abi -I"$inc" -c "$work/caller.c" -o "$work/c.o" 2> "$work/c.log" &&
            ok "C11 caller compiles ${abi:-ILP32}" || { cat "$work/c.log"; fail "C11 caller ${abi:-ILP32}"; }
        cp "$work/caller.c" "$work/caller.cpp"
        "$ppu_cxx" -std=c++17 -Wall -Wextra -Werror $abi -I"$inc" -c "$work/caller.cpp" -o "$work/cxx.o" 2> "$work/cxx.log" &&
            ok "C++17 caller compiles ${abi:-ILP32}" || { cat "$work/cxx.log"; fail "C++17 caller ${abi:-ILP32}"; }
    done
fi

[ $status -eq 0 ] && echo "libcontrol_console: PASS" || echo "libcontrol_console: FAIL"
exit $status
