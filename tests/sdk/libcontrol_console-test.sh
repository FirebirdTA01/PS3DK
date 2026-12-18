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

lib_dir="$root/sdk/libcontrol_console"
core_src="$lib_dir/console.c"
vars_src="$lib_dir/variables.c"
perf_src="$lib_dir/perfdata.c"
shot_src="$lib_dir/screenshot.c"
net_src="$lib_dir/network.c"
core_test="$root/tests/sdk/libcontrol_console-host.c"
vars_test="$root/tests/sdk/libcontrol_console-variables-host.c"
perf_test="$root/tests/sdk/libcontrol_console-perf-host.c"
net_test="$root/tests/sdk/libcontrol_console-network-host.c"
shot_test="$root/tests/sdk/libcontrol_console-shot-host.c"

host_build() { # <console.c> <variables.c> <perfdata.c> <network.c> <screenshot.c> <test source> <output> [extra flags]
    "$host_cc" -std=c11 -O1 -g -Wall -Wextra -Werror -D_GNU_SOURCE $sanitize $8 \
        -I"$lib_dir" -idirafter "$root/sdk/include" "$1" "$2" "$3" "$4" "$5" "$6" -o "$7"
}

host_cc="${CC:-cc}"
# AddressSanitizer + UBSan when the compiler has them: a use after free fails the run.
sanitize=""
if command -v "$host_cc" > /dev/null 2>&1 &&
    echo "int main(void){return 0;}" | "$host_cc" -x c -fsanitize=address,undefined -o "$work/san" - > /dev/null 2>&1; then
    sanitize="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
fi
if command -v "$host_cc" > /dev/null 2>&1; then
    for t in core vars perf net shot shot-nogl; do
        test_src=$core_test
        flags=""
        [ $t = vars ] && test_src=$vars_test
        [ $t = perf ] && test_src=$perf_test
        [ $t = net ] && test_src=$net_test
        [ $t = shot ] && test_src=$shot_test
        [ $t = shot-nogl ] && { test_src=$shot_test; flags=-DSHOT_NO_GL; }
        if host_build "$core_src" "$vars_src" "$perf_src" "$net_src" "$shot_src" "$test_src" "$work/host-$t" "$flags" > "$work/build-$t.log" 2>&1; then
            if ASAN_OPTIONS=detect_leaks=1 timeout 60 "$work/host-$t" > "$work/run-$t.log" 2>&1; then
                ok "host: $(tail -1 "$work/run-$t.log")"
            else
                cat "$work/run-$t.log"
                fail "host test ($t) failed"
            fi
        else
            cat "$work/build-$t.log"
            fail "host build ($t) failed"
        fi
    done

    # Controls: each sed expression breaks one behaviour; the test must fail.
    controls=(
        'core|s/cc_puts(r, CC_NEW_CONNECTION_MARKER);/(void)0;/'
        'core|s/if (cc.initialized)\n\t\treturn CELL_CONSOLE_OK;/if (0)\n\t\treturn CELL_CONSOLE_OK;/'
        'core|s/return cc.initialized ? 1 : 0;/return 1;/'
        'core|s/c->continuation = p;/(void)p;/'
        'core|s/if (res == CELL_CONSOLE_INPUT_NOT_PROCESSED)/if (0)/'
        'core|s/cc_flush(r); \/\* no-op if the connection went away \*\//(void)0;/'
        'core|s/t->func(t->priv);/(void)t;/'
        'core|s/++lines;/(void)0;/'
        'core|s/cellConsoleFree(heap);/(void)heap;/'
        'core|s/"%-\*s %s\\n", CC_KEYWORD_WIDTH, p->keyword/"%-*s  %s\\n", CC_KEYWORD_WIDTH, p->keyword/'
        'core|s/c->compatibility = (unsigned int)level;/(void)level;/'
        'core|s/cc.run_state = CC_PAUSED; }/cc.run_state = CC_RUNNING; }/'
        'core|s/return CC_RESULT(CELL_CONSOLE_ENOMEM);\n}\n\nunsigned int cellConsoleConnectionRemove/return 0;\n}\n\nunsigned int cellConsoleConnectionRemove/'
        # callback lifetimes: free at once instead of deferring, forget generations, keep running a replaced batch
        'core|s/if (cc.busy) {\n\t\t\tp->dead = 1;/if (0) {\n\t\t\tp->dead = 1;/'
        'core|s/if (cc.busy) {\n\t\t\tt->dead = 1;/if (0) {\n\t\t\tt->dead = 1;/'
        'core|s/c->generation = ++cc.generations\[i\];/c->generation = 0;/'
        'core|s/while (pos < len \&\& cc_live(r)) {/while (pos < len) {/'
        'core|s/if (res == CELL_CONSOLE_NEED_NEXT_INPUT \&\& !p->dead)/if (res == CELL_CONSOLE_NEED_NEXT_INPUT)/'

        # the variable tracker (variables.c)
        'vars|s/value.member % p->m_multiple.member == 0/1/'
        'vars|s/if (v->validate \&\& !v->validate(/if (0 \&\& !v->validate(/'
        'vars|s/if (!v->dead) \/\* the validator may have removed it \*\//if (1)/'
        'vars|s/if (cc_busy()) {\n\t\t\tv->dead = 1;/if (0) {\n\t\t\tv->dead = 1;/'
        'vars|s/INT8_MIN, INT8_MAX/INT32_MIN, INT32_MAX/'
        'vars|s/(%s) %s: %s/(%s) %s = %s/'
        'vars|s/value, rec);/value, f);/'
        'core|s/cc_puts(r, "<COMMAND_DUMP_START>\\n");/(void)0;/'
        'core|s/if (level < CC_MIN_COMPATIBILITY) {/if (0) {/'
        'core|s/\*field = \*args++;/args++;/'
        'vars|s/return ccv.var_count;/return CELL_CONSOLE_OK;/'
        'vars|s/return CCV_RESULT(CELL_CONSOLE_EINVAL); \/\* remove its variables first \*\//(void)0;/'
        'vars|s/value_len >= v->capacity/value_len > v->capacity/'
        'vars|s/ || p->m_multiple.member == -1//'
        'vars|s/return x == 0;\n}/return 1;\n}/'
        'vars|s/while (s \* 2 <= x)/while (s <= x * 0.5)/'
        'vars|s/if (!ccv_number_start(s, 0, 0))/if (0)/'
        'vars|s/if (!ccv_number_start(s, 1, 0))/if (0)/'
        # performance data (perfdata.c)
        'perf|s/memcpy(s->published, s->values, s->ncols \* sizeof(uint64_t));/(void)0;/'
        'perf|s/if (found)\n\t\t\tccp.current = found;/(void)found;/'
        'perf|s/if (bad || n == 0) {/if (n == 0) {/'
        'perf|s/if (cc_busy()) {\n\t\ts->dead = 1;/if (0) {\n\t\ts->dead = 1;/'
        'perf|s/if (uiIndex >= s->ncols)/if (0)/'
        'perf|s/(unsigned)type > CELL_CONSOLE_PERF_TYPE_UINT64/0/'
        'perf|s/if (ccp.current == s)\n\t\tccp.current = NULL;/(void)0;/'
        'perf|s/cc_printf(r, "PERF_DATA_SETS,%u", n);/cc_printf(r, "PERF_DATA_SETS %u", n);/'
        # the TCP server (network.c)
        'net|s/\t\t\tc->closed = 1; \/\* the rest/\t\t\t(void)0; \/\* the rest/'
        'net|s/if (nl || c->len == sizeof c->buf) {/if (nl) {/'
        'net|s/#define CCN_MAX_CLIENTS 8/#define CCN_MAX_CLIENTS 64/'
        # the screenshot plugin (screenshot.c)
        'shot|s/if (!pcFile || !\*pcFile || uiWidth/if (!pcFile || uiWidth/'
        'shot|s/(int)(uiY + r)/(int)uiY/'
        'shot|s/32, 0,                       \/\* bits per pixel/24, 0,                       \/* bits per pixel/'
        'shot|s/if (pixels \&\& !glReadPixels)\n\t\treturn CELL_CONSOLE_IO_ERROR;/if (0)\n\t\treturn CELL_CONSOLE_IO_ERROR;/'
        'shot|s/\t\tadded = 1;/\t\t(void)0;/'
        'shot|s/if (added)\n\t\treturn CELL_CONSOLE_OK;/(void)added;/'
        'shot|s/!ccs_uint(hs, \&h)/!ccs_uint(ws, \&h)/'
        'shot|s/(long long)w - 1, (long long)h - 1/(long long)w, (long long)h/'
        'shot|s/row\[i \* 4u\] = row\[i \* 4u + 2u\];/(void)0;/'
    )
    n=0
    for entry in "${controls[@]}"; do
        n=$((n + 1))
        which=${entry%%|*}
        expr=${entry#*|}
        case "$which" in
            vars) target=$vars_src; test_src=$vars_test ;;
            perf) target=$perf_src; test_src=$perf_test ;;
            net) target=$net_src; test_src=$net_test ;;
            shot) target=$shot_src; test_src=$shot_test ;;
            *) target=$core_src; test_src=$core_test ;;
        esac
        sed -z "$expr" "$target" > "$work/control$n.c"
        if cmp -s "$target" "$work/control$n.c"; then
            fail "control $n did not change the library (pattern no longer matches): $expr"
            continue
        fi
        c_src=$core_src; v_src=$vars_src; p_src=$perf_src; n_src=$net_src; s_src=$shot_src; c_flags=""
        case "$which" in
            vars) v_src=$work/control$n.c ;;
            perf) p_src=$work/control$n.c ;;
            net) n_src=$work/control$n.c ;;
            shot) s_src=$work/control$n.c ;;
            *) c_src=$work/control$n.c ;;
        esac
        # the no-GL refusal is only reachable in the build without a glReadPixels
        case "$expr" in *glReadPixels*) c_flags=-DSHOT_NO_GL ;; esac
        host_build "$c_src" "$v_src" "$p_src" "$n_src" "$s_src" "$test_src" "$work/control$n" "$c_flags" > "$work/control$n.log" 2>&1
        if [ $? -ne 0 ]; then
            fail "control $n does not build"
            continue
        fi
        ASAN_OPTIONS=detect_leaks=0 timeout 60 "$work/control$n" > "$work/control$n.run" 2>&1
        rc=$?
        if [ $rc -eq 0 ]; then
            fail "control $n was NOT caught by the host test: $expr"
        elif [ $rc -eq 124 ]; then
            fail "control $n only timed out (no failing check reported): $expr"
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
    # The SDK data root differs by layout: a source-tree/stage install puts it
    # under $PS3DEV/ps3dk, the extracted release puts it under $PS3DEV directly
    # (or wherever $PS3DK points). Take the prefix that is set; do not mix them.
    if [ -n "${PS3DK:-}" ]; then
        sdk_data="$PS3DK"
    elif [ -d "$ps3dev/ps3dk/ppu" ]; then
        sdk_data="$ps3dev/ps3dk"
    else
        sdk_data="$ps3dev"
    fi
    inc="$sdk_data/ppu/include"
    funcs="cellConsoleInit cellConsoleInitWithAllocator cellConsoleInitialized cellConsoleGetCompatibility
           cellConsoleMemalign cellConsoleFree cellConsoleConnectionAdd cellConsoleConnectionRemove cellConsolePrintf
           cellConsoleFlush cellConsolePoll cellConsoleProcessBatch cellConsoleInputProcessorAdd
           cellConsoleInputProcessorRemove cellConsoleRecurringTaskAdd cellConsoleRecurringTaskRemove
           cellConsoleVariableAddGroup cellConsoleVariableAddGroupWithNamespace cellConsoleVariableRemoveGroup
           cellConsoleVariableRemove cellConsoleVariableValidateNumeric cellConsoleVariableAddInt8
           cellConsoleVariableAddUInt8 cellConsoleVariableAddInt16 cellConsoleVariableAddUInt16
           cellConsoleVariableAddInt32 cellConsoleVariableAddUInt32 cellConsoleVariableAddInt64
           cellConsoleVariableAddUInt64 cellConsoleVariableAddFloat cellConsoleVariableAddDouble
           cellConsoleVariableAddBool cellConsoleVariableAddString cellConsoleVariableAddValidatedInt8
           cellConsoleVariableAddValidatedUInt8 cellConsoleVariableAddValidatedInt16
           cellConsoleVariableAddValidatedUInt16 cellConsoleVariableAddValidatedInt32
           cellConsoleVariableAddValidatedUInt32 cellConsoleVariableAddValidatedInt64
           cellConsoleVariableAddValidatedUInt64 cellConsoleVariableAddValidatedFloat
           cellConsoleVariableAddValidatedDouble cellConsoleVariableAddValidatedBool
           cellConsoleVariableAddValidatedString
           cellConsolePerfDataSetColumns cellConsolePerfDataSetColumnList cellConsolePerfDataSetGroups
           cellConsolePerfDataSetGroupList cellConsolePerfDataSetGroupMap cellConsolePerfDataSetGroupMapList
           cellConsolePerfDataSetValues cellConsolePerfDataSetValueList cellConsolePerfDataSetValueByName
           cellConsolePerfDataSetValueByIndex cellConsolePerfDataIncrementDataCounter cellConsolePerfDataFree
            cellConsoleNetworkInitialize cellConsoleNetworkServerInit"
     # Resolve each archive across the two layouts; report the path actually used,
     # and name both candidate paths when neither exists.
     for abi in "" lp64; do
         sub="ppu/lib"; [ -n "$abi" ] && sub="ppu/lib/lp64"
         lib=""
         tried=""
         for cand in "$sdk_data/$sub/libcontrol_console_ppu.a" "$ps3dev/ps3dk/$sub/libcontrol_console_ppu.a" "$ps3dev/$sub/libcontrol_console_ppu.a"; do
             case " $tried " in *" $cand "*) continue ;; esac
             tried="$tried $cand"
             if [ -f "$cand" ]; then lib="$cand"; break; fi
         done
         if [ -z "$lib" ]; then
             fail "missing libcontrol_console_ppu.a under $sub (looked in:$tried)"
             continue
         fi
         ok "using $lib"
        defined=$("$nm_tool" "$lib" 2> /dev/null | awk '$2 == "T" || $2 == "D" || $2 == "B" || $2 == "R" {print $3}')
        missing=0
        for f in $funcs; do
            printf '%s\n' "$defined" | grep -qxF "$f" || printf '%s\n' "$defined" | grep -qxF ".$f" || { fail "$lib lacks $f"; missing=1; }
        done
        [ $missing -eq 0 ] && ok "$(basename "$(dirname "$lib")")/$(basename "$lib") defines all $(echo $funcs | wc -w) functions"
        # Every other global symbol must stay in the library's reserved prefix, so an
        # application's own names can never collide with the archive's internals.
        stray=$(printf '%s\n' "$defined" | grep -vE '^\.?(cellConsole|__ps3dk_ccon_)' | sort -u | tr '\n' ' ')
        if [ -n "$stray" ]; then
            fail "$lib defines global symbols outside the reserved prefix: $stray"
        else
            ok "$(basename "$lib"): no global symbols outside cellConsole* and __ps3dk_ccon_*"
        fi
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
