#!/usr/bin/env bash
# gcc-16.x 0096: taking the address of a GNU C nested function is refused
# with a diagnostic on CellOS Lv-2, in both data models.  An indirect call
# through the compact function descriptor loads no static chain, so such a
# pointer cannot work: before the patch ILP32 stopped with an internal
# compiler error and LP64 compiled code that faulted at run time.
#
#  1. ILP32 (the default) and -mlp64, each at -O0 and -O2: a nested function
#     passed as a pointer fails to compile (exit 1) with the "not supported
#     on CellOS Lv-2" error and no internal compiler error.
#  2. Same settings: nested functions that are only called directly, and an
#     ordinary function pointer, still compile (exit 0).
#  3. Same settings: an address taken only on a path the optimiser deletes
#     (if (0) take (inner);) is refused too.  The policy is conservative on
#     purpose: nested functions are lowered before dead code is removed.
#  4. -ftrampoline-impl=heap is refused (exit 1, "not supported on CellOS
#     Lv-2"); -ftrampoline-impl=stack compiles a plain function.
#
# usage: cell-nested-fn-address-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler does not print the 0096 error for row 1 at -mlp64 (a compiler
#   without 0096: the red control).  A named compiler never skips.  Exit 0
#   pass (or skip), 1 fail, 2 usage or missing input.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/addr.c" <<'SRC'
extern void take (int (*) (void));
int outer (int i)
{
  int inner (void) { return i * 3 + 1; }
  take (inner);
  return 0;
}
SRC
cat > "$work/direct.c" <<'SRC'
int outer (int i)
{
  int inner (int k) { return i + k; }
  return inner (1) + inner (2);
}
static int plain (void) { return 3; }
int (*get_plain (void)) (void) { return plain; }
SRC
cat > "$work/dead.c" <<'SRC'
extern void take (int (*) (void));
int outer (int i)
{
  int inner (void) { return i; }
  if (0)
    take (inner);
  return i;
}
SRC
echo 'int plain (void) { return 0; }' > "$work/plain.c"
msg='not supported on CellOS Lv-2'
named=1
if [ -z "$gcc" ]; then
    named=0
    gcc="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    [ -x "$gcc" ] || gcc="$gcc.exe"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$gcc" ]; then
        echo "SKIP: cell-nested-fn-address-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$gcc" ] || { echo "cell-nested-fn-address: no compiler at '$gcc'"; exit 2; }

if [ "$named" = 0 ]; then
    "$gcc" -O2 -mcpu=cell -mlp64 -S -o "$work/probe.s" "$work/addr.c" 2> "$work/probe.err"
    if ! grep -q "$msg" "$work/probe.err"; then
        echo "SKIP: cell-nested-fn-address-test (compiler without gcc-16.x 0096)"; exit 0
    fi
fi

status=0
for abi in "" "-mlp64"; do
    for opt in -O0 -O2; do
        name="${abi:-ilp32} $opt"
        "$gcc" $opt -mcpu=cell $abi -S -o "$work/a.s" "$work/addr.c" 2> "$work/a.err"; rc=$?
        if [ "$rc" -ne 1 ] || grep -q 'internal compiler error' "$work/a.err" || ! grep -q "$msg" "$work/a.err"; then
            echo "FAIL: $name address taken: exit $rc, want 1 with the Lv-2 error: $(grep -m1 -E 'error' "$work/a.err")"
            status=1
        else
            echo "PASS: $name address taken is refused"
        fi
        if "$gcc" $opt -mcpu=cell $abi -S -o "$work/d.s" "$work/direct.c" 2> "$work/d.err"; then
            echo "PASS: $name direct calls compile"
        else
            echo "FAIL: $name direct calls: $(grep -m1 -E 'error' "$work/d.err")"; status=1
        fi
        "$gcc" $opt -mcpu=cell $abi -S -o "$work/x.s" "$work/dead.c" 2> "$work/x.err"; rc=$?
        if [ "$rc" -eq 1 ] && grep -q "$msg" "$work/x.err" && ! grep -q 'internal compiler error' "$work/x.err"; then
            echo "PASS: $name dead-path address is refused (conservative)"
        else
            echo "FAIL: $name dead-path address: exit $rc, want 1 with the Lv-2 error"; status=1
        fi
        "$gcc" $opt -mcpu=cell $abi -ftrampoline-impl=heap -S -o "$work/h.s" "$work/plain.c" 2> "$work/h.err"; rc=$?
        if [ "$rc" -eq 1 ] && grep -q "trampoline-impl=heap.*$msg" "$work/h.err"; then
            echo "PASS: $name -ftrampoline-impl=heap is refused"
        else
            echo "FAIL: $name -ftrampoline-impl=heap: exit $rc, want 1 with the Lv-2 error"; status=1
        fi
        if "$gcc" $opt -mcpu=cell $abi -ftrampoline-impl=stack -S -o "$work/h.s" "$work/plain.c" 2> "$work/h.err"; then
            echo "PASS: $name -ftrampoline-impl=stack compiles"
        else
            echo "FAIL: $name -ftrampoline-impl=stack: $(grep -m1 error "$work/h.err")"; status=1
        fi
    done
done
[ "$status" = 0 ] && echo "cell-nested-fn-address-test: PASS" || echo "cell-nested-fn-address-test: FAIL"
exit $status
