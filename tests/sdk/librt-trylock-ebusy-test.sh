#!/usr/bin/env bash
# librt's pthread_mutex_trylock returns EBUSY BY NAME: the value <errno.h> gives EBUSY on the target.
#
# Since newlib patch 0020 the E* names on the PS3 LV2 target are the Lv-2 status codes, so EBUSY is 0x8001000A
# and a trylock on a held mutex must return exactly that; before 0020 (or with GCC 12.4's runtime) EBUSY is the
# POSIX 16.  Either way the function must return the value a caller compares against BY NAME - the bug this test
# was written for was pthread.c returning one value while <errno.h> gave callers the other.
#
# HEURISTIC, presence only (review): preprocesses EBUSY with the target compiler (the installed headers
# decide), then disassembles pthread_mutex_trylock in an installed librt.a and requires that it materialises THAT
# value and never the other one.  The Lv-2 0x8001000A can be built two ways: loaded literally (lis rN,-32767
# then ori rN,rN,10) or derived from the syscall result (GCC 16 folds EBUSY out of the EDEADLK compare:
# xoris rN,rM,32769; cmpwi rN,8; addi rK,rM,2 — 0x80010008 + 2); POSIX 16 is li rN,16.  It proves which
# constants the function builds, not what it returns: the executed evidence is the errno-lv2 regression row (a
# held mutex's trylock returning the target EBUSY, the EDEADLK fold included, both ABIs).
# Optional $1: the librt.a to test (default: $PS3DK/ppu/lib/librt.a).
set -euo pipefail

if [ -z "${PS3DK:-}" ] && [ -z "${1:-}" ]; then
    echo "librt-trylock-ebusy: SKIP (set PS3DK to an installed SDK or pass a librt.a)"
    exit 0
fi

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
note() { printf 'librt-trylock-ebusy-test: %s\n' "$*"; }

librt="${1:-$PS3DK/ppu/lib/librt.a}"
[ -f "$librt" ] || fail "no librt.a at $librt"
librt="$(cd "$(dirname "$librt")" && pwd -P)/$(basename "$librt")"

bindir=""
for d in "${PS3DEV:-}/ppu/bin" "${PS3DK:-}/ppu/bin"; do
    if [ -x "$d/powerpc64-ps3-elf-objdump" ] || [ -x "$d/powerpc64-ps3-elf-objdump.exe" ]; then
        bindir="$d"; break
    fi
done
if [ -z "$bindir" ]; then
    command -v powerpc64-ps3-elf-objdump > /dev/null || fail "powerpc64-ps3-elf-objdump not found"
    bindir="$(dirname "$(command -v powerpc64-ps3-elf-objdump)")"
fi

tmp=$(mktemp -d)
[ -n "${KEEP_TMP:-}" ] || trap 'rm -rf "$tmp"' EXIT

# EBUSY as the target's <errno.h> defines it
printf '#include <errno.h>\nEBUSY_IS EBUSY\n' > "$tmp/e.c"
pp=$("$bindir/powerpc64-ps3-elf-gcc" -E -P "$tmp/e.c") || fail "preprocessing <errno.h> failed"
val=$(sed -n 's/^EBUSY_IS *//p' <<<"$pp" | tr -d ' ()')
case "$val" in
    16) want=posix ;;
    -2147418102|0x8001000A|0x8001000a) want=lv2 ;;
    *) fail "unexpected EBUSY value from <errno.h>: '$val'" ;;
esac

(cd "$tmp" && "$bindir/powerpc64-ps3-elf-ar" x "$librt" pthread.o) || fail "librt.a has no pthread.o"
# The section name follows the function name: the runtime's internal wrappers
# are __ps3_pthread_* (newlib patch 0020 onwards); older builds emit
# .text.pthread_mutex_trylock.  Accept either.
trylock_sec=""
for sec in .text.__ps3_pthread_mutex_trylock .text.pthread_mutex_trylock; do
    if "$bindir/powerpc64-ps3-elf-objdump" -d -j "$sec" "$tmp/pthread.o" > "$tmp/trylock.s" 2> /dev/null &&
        grep -q 'blr' "$tmp/trylock.s"; then
        trylock_sec="$sec"
        break
    fi
done
[ -n "$trylock_sec" ] || fail "pthread.o has no pthread_mutex_trylock code (tried .text.__ps3_pthread_mutex_trylock and .text.pthread_mutex_trylock)"

# Two ways the Lv-2 0x8001000A is built: loaded literally (lis N,-32767 then
# ori N,N,10 into that register), or derived from the EDEADLK compare (GCC 16:
# xoris R,N,32769 makes 0x8001xxxx from the sign-extended result, cmpwi R,8
# tests the EDEADLK low half, addi K,N,2 folds it to EBUSY).  The derived form
# counts only when all three appear on the same registers: the xoris alone is
# just the EDEADLK compare, which a function that never returns EBUSY also has.
# objdump lines are "addr: bytes mnemonic operands"; the hex bytes are
# space-separated too, so the mnemonic is the field before the last and the
# bare operand list is $(NF); regs() splits it into comma-separated tokens.
lv2=$(awk '
    NF >= 2 && $(NF-1) == "lis" && $NF ~ /^r[0-9]+,-32767$/ {
        split($NF, a, ","); gsub(/[ \t]/, "", a[1]); if (a[2] == "-32767") hi[a[1]] = 1
    }
    NF >= 2 && $(NF-1) == "ori" && $NF ~ /^r[0-9]+,r[0-9]+,10$/ {
        split($NF, a, ","); gsub(/[ \t]/, "", a[2]); if (a[3] == "10" && (a[2] in hi)) print "literal lis/ori 0x8001000A"
    }
    NF >= 2 && $(NF-1) == "xoris" && $NF ~ /^r[0-9]+,r[0-9]+,32769$/ {
        split($NF, a, ","); gsub(/[ \t]/, "", a[1]); if (a[3] == "32769") xr[a[1]] = a[2]
    }
    NF >= 2 && $(NF-1) == "cmpwi" && $NF ~ /^r[0-9]+,8$/ {
        split($NF, a, ","); gsub(/[ \t]/, "", a[1]); if (a[2] == "8" && (a[1] in xr)) cmp[a[1]] = 1
    }
    NF >= 2 && $(NF-1) == "addi" && $NF ~ /^r[0-9]+,r[0-9]+,2$/ {
        split($NF, a, ","); gsub(/[ \t]/, "", a[2])
        if (a[3] == "2")
            for (R in xr)
                if (xr[R] == a[2] && (R in cmp)) derived = 1
    }
    END { if (derived) print "xoris/cmpwi/addi-derived EBUSY fold" }
' "$tmp/trylock.s")
posix=$(grep -E 'li[[:space:]]+r[0-9]+,16$' "$tmp/trylock.s" || true)
if [ $want = lv2 ]; then
    [ -n "$lv2" ] || fail "<errno.h> EBUSY is the Lv-2 0x8001000A, but pthread_mutex_trylock never materialises it"
    [ -z "$posix" ] || fail "<errno.h> EBUSY is the Lv-2 0x8001000A, but pthread_mutex_trylock loads POSIX 16: $posix"
else
    [ -n "$posix" ] || fail "<errno.h> EBUSY is POSIX 16, but pthread_mutex_trylock never loads 16"
    [ -z "$lv2" ] || fail "<errno.h> EBUSY is POSIX 16, but pthread_mutex_trylock returns the Lv-2 0x8001000A: $lv2"
fi
note "PASS ($librt: EBUSY by name = $val, $want)"
