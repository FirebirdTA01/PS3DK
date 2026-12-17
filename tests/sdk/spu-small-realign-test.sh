#!/usr/bin/env bash
# Copies of 2 to 8 bytes between neighbouring elements, from an address whose
# alignment the compiler does not know.  GCC made one small vector of them and
# read it with the mask for whole quadwords: a->x[2] and a->x[3] gave x[0] and
# x[1] when a was 16-byte aligned.
#
# usage: spu-small-realign-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-small-realign: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
gcc=$ps3dev/spu/bin/spu-elf-gcc
t=$(mktemp -d) || exit 1
trap 'rm -f "$t/a.c" "$t/a.opt"; rmdir "$t"' EXIT
cat > "$t/a.c" <<'C'
struct words { unsigned x[8]; };
struct halves { unsigned short x[16]; };
struct bytes { unsigned char x[32]; };
unsigned w[4] __attribute__((aligned(16)));
unsigned short h[8] __attribute__((aligned(16)));
unsigned char b[16] __attribute__((aligned(16)));
void words2(const struct words *s) { w[0] = s->x[2]; w[1] = s->x[3]; }
void halves4(const struct halves *s) { h[0] = s->x[4]; h[1] = s->x[5]; h[2] = s->x[6]; h[3] = s->x[7]; }
void halves2(const struct halves *s) { h[0] = s->x[6]; h[1] = s->x[7]; }
void bytes8(const struct bytes *s) { for (int i = 0; i < 8; i++) b[i] = s->x[8 + i]; }
void bytes4(const struct bytes *s) { for (int i = 0; i < 4; i++) b[i] = s->x[12 + i]; }
void bytes2(const struct bytes *s) { b[0] = s->x[14]; b[1] = s->x[15]; }
void quadword(const unsigned *s) { for (int i = 0; i < 4; i++) w[i] = s[i]; }
C
bad=0; n=0
fail() { echo "spu-small-realign: FAIL $*"; bad=1; }
for level in -O1 -O2 -O3 -Os; do
    "$gcc" $level -fdump-tree-optimized="$t/a.opt" -S -o /dev/null "$t/a.c" || { fail "$level: does not compile"; continue; }
    found=$(awk '/^;; Function / { f = $3 } /REALIGN_LOAD/ { print f }' "$t/a.opt" | sort -u | tr '\n' ' ')
    n=$((n + 1)); [ -z "${found/quadword /}" ] || fail "$level: small vectors read with the quadword mask in: $found"
    # whole quadwords are right and must stay
    if [ $level = -O3 ]; then
        n=$((n + 1)); [[ $found == *"quadword "* ]] || fail "$level: the loop over a quadword is not a vector any more"
    fi
done
[ $bad -eq 0 ] && echo "PASS: spu-small-realign-test ($n checks)" || { echo "FAIL: spu-small-realign-test"; exit 1; }
