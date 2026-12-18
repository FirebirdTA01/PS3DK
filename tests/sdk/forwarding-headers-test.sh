#!/usr/bin/env bash
# Forwarding headers: cell/spurs/*_types.h, cell/spurs/*_cpp.h, cell/sync/*_types.h.
#
# WHAT IT FIXES / PINS
# Programs that include the Cell OS <cell/spurs/X_types.h> or
# <cell/sync/X_types.h> path (or the *_cpp.h partners) must compile.
# Each of these headers forwards to the one header that carries the types.
#
# THE TEST
# 1. Each forwarding header alone, in its own translation unit, compiles on
#    PPU (C gnu99, C c11, C++ gnu++98, C++ c++17; ILP32 and LP64) and SPU.
# 2. A TU that includes every forwarding header and touches one type from
#    each target compiles on PPU and SPU.
# 3. Control: with only the pre-existing headers on the path, the all-types
#    TU fails, and the error names one of the new headers.
#
# SKIPS without PS3DEV.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
ps3dev="${PS3DEV:-}"
if [ -z "$ps3dev" ] && [ -d "$repo_root/stage/ps3dev" ]; then
    ps3dev="$repo_root/stage/ps3dev"
fi

ppucc=""
spucc=""
[ -n "$ps3dev" ] && [ -x "$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc" ] && ppucc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
[ -n "$ps3dev" ] && [ -x "$ps3dev/spu/bin/spu-elf-gcc" ] && spucc="$ps3dev/spu/bin/spu-elf-gcc"

skip() { printf 'forwarding-headers: SKIP (%s)\n' "$1"; exit 0; }
[ -n "$ppucc" ] || skip "PPU toolchain not found under PS3DEV=$ps3dev"
[ -n "$spucc" ] || skip "SPU toolchain not found under PS3DEV=$ps3dev"

inc="$repo_root/sdk/include"
inc_spu="$repo_root/sdk/include-spu"
inc_job="$repo_root/sdk/libspurs_job/include"
[ -d "$inc/cell/spurs" ] || skip "sdk/include/cell/spurs not found"

work="$(mktemp -d "${TMPDIR:-/tmp}/fwd-headers.XXXXXX")"
trap 'rm -rf "$work"' EXIT

status=0

# --- forwarding headers under test (full include paths) ----------------------
fwd="cell/spurs/barrier_types.h
cell/spurs/event_flag_types.h
cell/spurs/lfqueue_types.h
cell/spurs/policy_module_types.h
cell/spurs/queue_types.h
cell/spurs/semaphore_types.h
cell/spurs/task_exit_code_types.h
cell/spurs/workload_types.h
cell/spurs/exception_common_types.h
cell/spurs/types_cpp.h
cell/spurs/task_types_cpp.h
cell/spurs/task1_types_cpp.h
cell/spurs/job_chain_types_cpp.h
cell/spurs/job_context_types.h
cell/sync/barrier_types.h
cell/sync/lfqueue_types.h
cell/sync/mutex_types.h
cell/sync/queue_types.h
cell/sync/rwm_types.h"

# --- 1. each forwarding header alone --------------------------------------
# PPU: C gnu99, C c11, C++ gnu++98, C++ c++17; ILP32 and LP64 for C.
for h in $fwd; do
    printf '#include <%s>\nint main(void) { return 0; }\n' "$h" > "$work/probe.c"
    for std in -std=gnu99 -std=c11; do
        for abi in "" -mlp64; do
            if out=$("$ppucc" -x c $std $abi -Wall -Wextra -Werror \
                    -I"$inc" -c "$work/probe.c" -o "$work/probe.o" 2>&1); then
                echo "forwarding-headers: ok   PPU lone $h ($std ${abi:-ilp32})"
            else
                echo "forwarding-headers: FAIL PPU lone $h ($std ${abi:-ilp32})"
                printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -4
                status=1
            fi
        done
    done
done
for h in $fwd; do
    printf '#include <%s>\nint main(void) { return 0; }\n' "$h" > "$work/probe.cpp"
    for std in -std=gnu++98 -std=c++17; do
        if out=$("$ppucc" -x c++ $std -Wall -Wextra -Werror \
                -I"$inc" -c "$work/probe.cpp" -o "$work/probe.o" 2>&1); then
            echo "forwarding-headers: ok   PPU lone $h ($std)"
        else
            echo "forwarding-headers: FAIL PPU lone $h ($std)"
            printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -4
            status=1
        fi
    done
done

# SPU: C gnu99. The SPU-side job_chain.h lives in sdk/libspurs_job/include
# and must be first on the path so cell/spurs/job_chain.h resolves to it,
# not to the PPU one in sdk/include.
for h in $fwd; do
    printf '#include <%s>\nint main(void) { return 0; }\n' "$h" > "$work/probe.c"
    if out=$("$spucc" -x c -std=gnu99 -Wall -Wextra -Werror \
            -I"$inc_job" -I"$inc_spu" -I"$inc" -c "$work/probe.c" -o "$work/probe.o" 2>&1); then
        echo "forwarding-headers: ok   SPU lone $h"
    else
        echo "forwarding-headers: FAIL SPU lone $h"
        printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -4
        status=1
    fi
done

# --- 2. all-types TU ------------------------------------------------------
cat > "$work/all.c" << 'EOF'
#include <cell/spurs/barrier_types.h>
#include <cell/spurs/event_flag_types.h>
#include <cell/spurs/lfqueue_types.h>
#include <cell/spurs/policy_module_types.h>
#include <cell/spurs/queue_types.h>
#include <cell/spurs/semaphore_types.h>
#include <cell/spurs/task_exit_code_types.h>
#include <cell/spurs/workload_types.h>
#include <cell/spurs/exception_common_types.h>
#include <cell/spurs/types_cpp.h>
#include <cell/spurs/job_context_types.h>
#include <cell/sync/barrier_types.h>
#include <cell/sync/lfqueue_types.h>
#include <cell/sync/mutex_types.h>
#include <cell/sync/queue_types.h>
#include <cell/sync/rwm_types.h>
#include <cell/spurs/task_types_cpp.h>
#include <cell/spurs/task1_types_cpp.h>
#include <cell/spurs/job_chain_types_cpp.h>

CellSpursBarrier ppu_barrier;
CellSpursEventFlag ppu_ef;
CellSpursQueue ppu_queue;
CellSpursSemaphore ppu_sem;
CellSpursLFQueue ppu_lf;
CellSpursTaskExitCode ppu_ec;
CellSpursWorkloadId ppu_wid;
CellSpursModulePollStatus ppu_st;
CellSpursJobContext2 *ppu_jc;
int main(void) {
    (void)ppu_barrier; (void)ppu_ef; (void)ppu_queue; (void)ppu_sem;
    (void)ppu_lf; (void)ppu_ec; (void)ppu_wid; (void)ppu_st; (void)ppu_jc;
    return 0;
}
EOF

for std in -std=gnu99 -std=c11; do
    for abi in "" -mlp64; do
        if out=$("$ppucc" -x c $std $abi -Wall -Wextra -Werror \
                -I"$inc" -c "$work/all.c" -o "$work/all.o" 2>&1); then
            echo "forwarding-headers: ok   PPU all-types ($std ${abi:-ilp32})"
        else
            echo "forwarding-headers: FAIL PPU all-types ($std ${abi:-ilp32})"
            printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -8
            status=1
        fi
    done
done

if out=$("$ppucc" -x c++ -std=c++17 -Wall -Wextra -Werror \
        -I"$inc" -c "$work/all.c" -o "$work/all.o" 2>&1); then
    echo "forwarding-headers: ok   PPU all-types (c++17)"
else
    echo "forwarding-headers: FAIL PPU all-types (c++17)"
    printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -8
    status=1
fi

# SPU all-types: only the types that exist on the SPU side.
cat > "$work/all_spu.c" << 'EOF'
#include <cell/sync/barrier_types.h>
#include <cell/sync/queue_types.h>
#include <cell/sync/lfqueue_types.h>
#include <cell/sync/mutex_types.h>
#include <cell/sync/rwm_types.h>
#include <cell/spurs/barrier_types.h>
#include <cell/spurs/queue_types.h>
#include <cell/spurs/event_flag_types.h>
#include <cell/spurs/semaphore_types.h>
#include <cell/spurs/lfqueue_types.h>
#include <cell/spurs/task_exit_code_types.h>
#include <cell/spurs/workload_types.h>
#include <cell/spurs/job_context_types.h>

CellSpursBarrier sb;
CellSpursQueue sq;
CellSpursEventFlag ef;
CellSpursSemaphore sem;
CellSpursLFQueue lfq;
CellSpursTaskExitCode ec;
CellSpursJobContext2 *jc;
int main(void) {
    (void)sb; (void)sq; (void)ef; (void)sem; (void)lfq; (void)ec; (void)jc;
    return 0;
}
EOF

if out=$("$spucc" -x c -std=gnu99 -Wall -Wextra -Werror \
        -I"$inc_job" -I"$inc_spu" -I"$inc" -c "$work/all_spu.c" -o "$work/all_spu.o" 2>&1); then
    echo "forwarding-headers: ok   SPU all-types"
else
    echo "forwarding-headers: FAIL SPU all-types"
    printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -8
    status=1
fi

# --- 3. control: without the new headers the all-types TU must fail ----------
# The control path carries only the headers that existed before this change,
# so the all-types TU must fail, and the error must name one of the new
# headers (a "No such file" for cell/spurs/barrier_types.h or a
# cell/sync/X_types.h), proving the failure is the missing forwarder and
# not something else.
ctrl_dir="$work/ctrl"
mkdir -p "$ctrl_dir/cell/spurs" "$ctrl_dir/cell/sync"
for h in types.h exception_types.h job_chain_types.h task_types.h \
         job_queue_types.h system_workload_types.h trace_types.h; do
    cp "$inc/cell/spurs/$h" "$ctrl_dir/cell/spurs/$h" 2>/dev/null || true
done
for h in barrier.h error.h lfqueue.h mutex.h queue.h rwm.h; do
    cp "$inc/cell/sync/$h" "$ctrl_dir/cell/sync/$h" 2>/dev/null || true
done

# The control must NOT see the installed SDK's new forwarders, so compile it
# with -nostdinc: only $ctrl_dir is searched, and the all-types TU fails on the
# missing *_types.h headers (the ones this control deliberately does not copy).
ctrl_out=$("$ppucc" -x c -std=gnu99 -Wall -Wextra -Werror -nostdinc \
        -I"$ctrl_dir" -c "$work/all.c" -o "$work/ctrl.o" 2>&1) && ctrl_rc=0 || ctrl_rc=$?
ctrl_err=$(printf '%s\n' "$ctrl_out" | grep -E 'error' | head -4)
if [ "$ctrl_rc" -ne 0 ] && printf '%s\n' "$ctrl_out" | grep -qE 'cell/(spurs|sync)/[a-z0-9_]+(_types|_cpp)\.h.*(No such file|not found)'; then
    echo "forwarding-headers: ok   control: all-types TU fails without the new headers, error names a missing forwarder"
else
    echo "forwarding-headers: FAIL control: all-types TU did not fail with a missing-forwarder error (rc=$ctrl_rc)"
    printf '%s\n' "$ctrl_err" | sed 's/^/    /'
    status=1
fi

[ $status -eq 0 ] && echo "PASS: forwarding-headers-test"
exit $status