#!/usr/bin/env bash
# The SDK installs an SPU libsheap.a that defines the 18 public cellSheap /
# cellKeySheap functions plus the 13 low-level internal entry points declared
# in <cell/sheap/sheap_internal.h>, and nothing else outside its reserved
# __sheap_ prefix.  A program that calls all 31 plus every inline wrapper of
# SPU <cell/sheap.h> links against -lsheap -lsync -ldma -latomic with no
# undefined symbols, in C and in C++.
#
# usage: spu-sheap-link-test.sh [--ps3dev DIR] [--lib FILE] [--include-spu DIR]
#   the archives and headers come from $PS3DK (default DIR/ps3dk) unless
#   overridden via --lib / --include-spu.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
lib_override=""
inc_override=""
hostcc="${HOST_CC:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --lib) lib_override="$2"; shift 2 ;;
        --include-spu) inc_override="$2"; shift 2 ;;
        --host-cc) hostcc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--lib FILE] [--include-spu DIR] [--host-cc CC]" >&2; exit 2 ;;
    esac
done
status=0
fail() { echo "spu-sheap-link: FAIL: $*"; status=1; }
ok() { echo "spu-sheap-link: ok   $*"; }

# Host teardown fault-control test (runs even without PS3DEV when cc exists).
if [ -z "$hostcc" ]; then
    for cand in cc gcc clang; do
        if command -v "$cand" >/dev/null 2>&1; then
            hostcc="$cand"
            break
        fi
    done
fi
if [ -n "$hostcc" ]; then
    hwork=$(mktemp -d)
    if hout=$("$hostcc" -std=c11 -O2 -Wall -Wextra -Werror \
            "$root/tests/sdk/spu-sheap-teardown-host.c" -o "$hwork/td" 2>&1) \
            && "$hwork/td"; then
        ok "host teardown fault controls ($hostcc)"
    else
        fail "host teardown fault controls ($hostcc): $(printf '%s' "$hout" | head -6)"
    fi
    rm -rf "$hwork"
else
    echo "spu-sheap-link: SKIP host teardown test (no cc/gcc/clang in PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "spu-sheap-link: SKIP SPU link checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "spu-sheap-link: PASS (host only)"
    exit $status
fi
sdk="${PS3DK:-$ps3dev/ps3dk}"
cc="$ps3dev/spu/bin/spu-elf-gcc"
nm="$ps3dev/spu/bin/spu-elf-nm"
[ -x "$cc" ] && [ -x "$nm" ] || { fail "no SPU compiler under $ps3dev"; exit 1; }
lib="${lib_override:-$sdk/spu/lib/libsheap.a}"
[ -f "$lib" ] || { fail "no $lib"; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

exported="cellSheapInitialize cellSheapAllocate cellSheapFree cellSheapQueryMax
cellSheapQueryFree cellKeySheapInitialize
cellKeySheapBufferNew cellKeySheapBufferDelete cellKeySheapMutexNew
cellKeySheapMutexDelete cellKeySheapBarrierNew cellKeySheapBarrierDelete
cellKeySheapQueueNew cellKeySheapQueueDelete cellKeySheapRwmNew
cellKeySheapRwmDelete cellKeySheapSemaphoreNew cellKeySheapSemaphoreDelete
mfc_memset _cellSheapMemset _cellSheapInitialize
_cellKeySheapNewObject _cellKeySheapFinalizeNew
_cellKeySheapDeleteObject _cellKeySheapFinalizeDelete
cellNodeStateTreeSize cellNodeStateTreeInitialize
cellNodeStateTreeAllocateFromLeft cellNodeStateTreeFree
cellNodeStateTreeQueryMax cellNodeStateTreeQueryFree"

# The archive's global definitions: the 31 expected names, the rest reserved.
"$nm" -g --defined-only "$lib" 2>&1 | awk 'NF == 3 { print $3 }' | sort > "$work/defined.txt"
for name in $exported; do
    n=$(grep -cx "$name" "$work/defined.txt")
    [ "$n" = 1 ] && ok "defines $name" || fail "$name defined $n times"
done
extra=$(grep -v -x -F "$(printf '%s\n' $exported)" "$work/defined.txt" | grep -v '^__sheap_' || true)
[ -z "$extra" ] && ok "no other global names outside __sheap_" || fail "unexpected globals: $(echo $extra)"
"$nm" -u "$lib" | awk 'NF == 2 { print $2 }' | sort -u > "$work/imports.txt"
echo "spu-sheap-link: info archive imports: $(comm -23 "$work/imports.txt" "$work/defined.txt" | tr '\n' ' ')"

cat > "$work/all.c" <<'EOF'
#include <cell/sheap.h>

static unsigned char element[128] __attribute__((aligned(128)));
static uint32_t local_tree[32] __attribute__((aligned(128)));

int main(void)
{
    const uint64_t heap = 0x10000, keyed = 0x20000;
    CellKeySheapBuffer buffer;
    CellKeySheapMutex mutex;
    CellKeySheapBarrier barrier;
    CellKeySheapQueue queue;
    CellKeySheapRwm rwm;
    CellKeySheapSemaphore semaphore;
    uint64_t block, obj = 0, off = 0, tsz;
    int rc = 0;

    rc |= cellSheapInitialize(heap, 10240, 1);
    block = cellSheapAllocate(heap, 512);
    rc |= cellSheapQueryMax(heap) + cellSheapQueryFree(heap);
    rc |= cellSheapFree(heap, block);

    rc |= cellKeySheapInitialize(keyed, 10240, 2);
    block = cellKeySheapAllocate(keyed, 128);
    rc |= cellKeySheapQueryMax(keyed) + cellKeySheapQueryFree(keyed);
    rc |= cellKeySheapFree(keyed, block);

    rc |= cellKeySheapBufferNew(&buffer, keyed, 1, 256);
    rc |= (int)(cellKeySheapBufferGetEa(&buffer) + cellKeySheapBufferGetSize(&buffer));
    cellKeySheapBufferDelete(&buffer);

    rc |= cellKeySheapMutexNew(&mutex, keyed, 2);
    rc |= cellKeySheapMutexLock(&mutex) | cellKeySheapMutexTryLock(&mutex)
        | cellKeySheapMutexUnlock(&mutex);
    cellKeySheapMutexDelete(&mutex);

    rc |= cellKeySheapBarrierNew(&barrier, keyed, 3, 2);
    rc |= cellKeySheapBarrierNotify(&barrier) | cellKeySheapBarrierTryNotify(&barrier)
        | cellKeySheapBarrierWait(&barrier) | cellKeySheapBarrierTryWait(&barrier);
    cellKeySheapBarrierDelete(&barrier);

    rc |= cellKeySheapQueueNew(&queue, keyed, 4, 128, 4);
    rc |= cellKeySheapQueuePush(&queue, element, 3) | cellKeySheapQueueTryPush(&queue, element, 3)
        | cellKeySheapQueuePop(&queue, element, 3) | cellKeySheapQueueTryPop(&queue, element, 3)
        | cellKeySheapQueuePeek(&queue, element, 3) | cellKeySheapQueueTryPeek(&queue, element, 3)
        | (int)cellKeySheapQueueSize(&queue) | cellKeySheapQueueClear(&queue);
    cellKeySheapQueueDelete(&queue);

    rc |= cellKeySheapRwmNew(&rwm, keyed, 5, 128);
    rc |= cellKeySheapRwmReadBegin(&rwm, element, 4) | cellKeySheapRwmTryReadBegin(&rwm, element, 4)
        | cellKeySheapRwmReadEnd(&rwm, 4) | cellKeySheapRwmWrite(&rwm, element, 4)
        | cellKeySheapRwmTryWrite(&rwm, element, 4);
    cellKeySheapRwmDelete(&rwm);

    rc |= cellKeySheapSemaphoreNew(&semaphore, keyed, 6, 1);
    cellKeySheapSemaphoreP(&semaphore);
    cellKeySheapSemaphoreV(&semaphore);
    rc |= cellKeySheapSemaphoreTryP(&semaphore);
    cellKeySheapSemaphoreDelete(&semaphore);

    /* Low-level internal entry points (cell/sheap/sheap_internal.h). */
    mfc_memset(heap, 0x55, 64, 1);
    rc |= _cellSheapMemset(heap, 0xaa, 64, 1);
    rc |= _cellSheapInitialize(heap, 10240, 1, 0);
    rc |= _cellKeySheapNewObject(keyed, 7, &obj);
    rc |= _cellKeySheapFinalizeNew(keyed, 7, block);
    rc |= _cellKeySheapDeleteObject(keyed, 7, &obj);
    rc |= _cellKeySheapFinalizeDelete(keyed, 7);

    tsz = cellNodeStateTreeSize(1024);
    rc |= cellNodeStateTreeInitialize(local_tree, tsz, 1024);
    rc |= cellNodeStateTreeAllocateFromLeft(local_tree, 1024, 128, &off);
    rc |= (int)(cellNodeStateTreeQueryMax(local_tree, 1024)
                + cellNodeStateTreeQueryFree(local_tree, 1024));
    rc |= cellNodeStateTreeFree(local_tree, 1024, off);

    return rc != 0;
}
EOF
cp "$work/all.c" "$work/all.cpp"
inc_flags="-I$sdk/spu/include"
if [ -n "$inc_override" ]; then
    inc_flags="-I$inc_override $inc_flags"
fi
if [ -n "$lib_override" ]; then
    libs="$lib_override -L$sdk/spu/lib -lsync -ldma -latomic"
else
    libs="-L$sdk/spu/lib -lsheap -lsync -ldma -latomic"
fi
for src in all.c all.cpp; do
    extra_flags=""
    [ "$src" = all.cpp ] && extra_flags="-fno-exceptions -std=c++17"
    if "$cc" -O2 -Wall -Wextra -Werror $extra_flags $inc_flags "$work/$src" $libs \
           -o "$work/$src.elf" > "$work/$src.log" 2>&1; then
        # Weak references (w) from the startup files are allowed.
        undefined=$("$nm" -u "$work/$src.elf" | awk '$1 == "U" { print $2 }' | tr '\n' ' ')
        [ -z "$undefined" ] && ok "$src links with no undefined symbols" \
                            || fail "$src leaves undefined: $undefined"
        missing=""
        for name in $exported; do
            "$nm" "$work/$src.elf" | grep -q " T $name\$" || missing="$missing $name"
        done
        [ -z "$missing" ] && ok "$src defines all 31 exported functions" || fail "$src lacks:$missing"
    else
        fail "$src: $(grep -m3 -E 'error|undefined' "$work/$src.log" | tr '\n' ' ')"
    fi
done

[ "$status" -eq 0 ] && echo "spu-sheap-link: PASS"
exit $status
