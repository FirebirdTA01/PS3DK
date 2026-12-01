#!/usr/bin/env bash
# cellos-object-link-test.sh — the PPU linker links Cell OS Lv-2 objects built
# by the platform's own toolchain (patch 0009): their ELF header carries
# e_flags 0x1000000, and each 8-byte function descriptor's TOC word is
# relocation 107 in .opd (symbol 0, addend 0), which the 64-bit ELF ABI
# numbers R_PPC64_TLSGD.
#
# A synthetic object of that shape (assembled here, its e_flags set by this
# script: no platform bytes) is linked with an object written the way our
# compiler writes descriptors (.long entry, .TOC.).  Both TOC words must be
# the .TOC. value, no relocation 107 may survive, and the 0x1000001 variant
# (marker plus ABI version 1) must link too.
# usage: cellos-object-link-test.sh [--ps3dev DIR] [--ld PATH]
set -u
ps3dev="${PS3DEV:-}"; ld=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --ld) ld="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--ld PATH]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "cellos-object-link: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
bin="$ps3dev/ppu/bin/powerpc64-ps3-elf"
ext=""; [ -x "$bin-as" ] || ext=".exe"
as="$bin-as$ext"; readelf="$bin-readelf$ext"; nm="$bin-nm$ext"; objdump="$bin-objdump$ext"
[ -n "$ld" ] || ld="$bin-ld$ext"
command -v python3 >/dev/null 2>&1 || { echo "cellos-object-link: SKIP (no python3)"; exit 0; }
status=0
n_ok=0
ok() { echo "cellos-object-link: ok   $*"; n_ok=$((n_ok + 1)); }
fail() { echo "cellos-object-link: FAIL $*"; status=1; }
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT

cat > "$work/lv2.s" <<'S'
	.section ".text","ax"
	.align 2
.L.lv2fn:
	blr
	.section ".opd","aw"
	.align 2
	.globl lv2fn
lv2fn:
	.long .L.lv2fn
	.reloc ., R_PPC64_TLSGD, 0
	.long 0
S
cat > "$work/ours.s" <<'S'
	.section ".text","ax"
	.align 2
	.globl _start
.L._start:
	blr
.L.ourfn:
	blr
	.section ".toc","aw"
	.long 0
	.section ".opd","aw"
	.align 2
	.globl ourfn
ourfn:
	.long .L.ourfn, .TOC.
_start:
	.long .L._start, .TOC.
S
"$as" -a64 -o "$work/lv2.o" "$work/lv2.s" && "$as" -a64 -o "$work/ours.o" "$work/ours.s" \
    || { echo "cellos-object-link: FAIL assembling the fixtures"; exit 1; }

set_flags() {   # OBJECT VALUE: write e_flags (big-endian ELF64 header, offset 0x30)
    python3 - "$1" "$2" <<'PY'
import sys, struct
p, v = sys.argv[1], int(sys.argv[2], 0)
b = bytearray(open(p, 'rb').read())
assert b[:4] == b'\x7fELF' and b[4] == 2 and b[5] == 2
b[0x30:0x34] = struct.pack('>I', v)
open(p, 'wb').write(b)
PY
}

word_at() {   # ELF SYMBOL OFFSET: the 32-bit word at the symbol's address + OFFSET
    local a; a=$("$nm" "$1" | awk -v s="$2" '$3==s{print $1}' | head -1)
    [ -n "$a" ] || { echo "none"; return; }
    "$objdump" -s --start-address=$((0x$a + $3)) --stop-address=$((0x$a + $3 + 4)) "$1" \
        | awk '/^ [0-9a-f]+ /{print $2; exit}'
}

for flags in 0x1000000 0x1000001; do
    cp "$work/lv2.o" "$work/lv2-$flags.o"
    set_flags "$work/lv2-$flags.o" "$flags"
    out="$work/a-$flags.out"
    if ! "$ld" -o "$out" "$work/ours.o" "$work/lv2-$flags.o" > "$work/ld-$flags.log" 2>&1; then
        fail "e_flags $flags: link failed: $(head -2 "$work/ld-$flags.log" | tr '\n' ' ')"
        continue
    fi
    toc=$("$nm" "$out" | awk '$3==".TOC."{print $1}')
    want=$(printf '%08x' $((0x$toc)))
    got_lv2=$(word_at "$out" lv2fn 4)
    got_ours=$(word_at "$out" ourfn 4)
    if [ "$got_lv2" = "$want" ] && [ "$got_ours" = "$want" ]; then
        ok "e_flags $flags: the Lv-2 descriptor's TOC word is .TOC. ($want), as in ours"
    else
        fail "e_flags $flags: TOC words lv2=$got_lv2 ours=$got_ours, .TOC.=$want"
    fi
    n=$("$readelf" -rW "$out" 2>/dev/null | grep -c 'TLSGD' || true)
    [ "$n" = 0 ] && ok "e_flags $flags: no relocation 107 left in the output" || fail "e_flags $flags: $n relocation(s) 107 left"
done

# A relocatable link of a marked object keeps the marker, so a final link
# of its output still resolves the descriptor.
cp "$work/lv2.o" "$work/lv2-r-in.o"; set_flags "$work/lv2-r-in.o" 0x1000000
if "$ld" -r -o "$work/lv2-r.o" "$work/lv2-r-in.o" > "$work/r.log" 2>&1; then
    f=$("$readelf" -h "$work/lv2-r.o" | awk '/Flags:/{sub(",", "", $2); print $2}')
    case $(( f & 0x1000000 )) in
        0) fail "ld -r dropped the Lv-2 marker (output e_flags $f)" ;;
        *) ok "ld -r keeps the Lv-2 marker (output e_flags $f)" ;;
    esac
    if "$ld" -o "$work/r-final.out" "$work/ours.o" "$work/lv2-r.o" > "$work/rf.log" 2>&1; then
        toc=$("$nm" "$work/r-final.out" | awk '$3==".TOC."{print $1}')
        [ "$(word_at "$work/r-final.out" lv2fn 4)" = "$(printf '%08x' $((0x$toc)))" ]             && ok "final link of the ld -r output: TOC word is .TOC."             || fail "final link of the ld -r output: TOC word $(word_at "$work/r-final.out" lv2fn 4), .TOC.=$toc"
    else
        fail "final link of the ld -r output failed: $(head -2 "$work/rf.log" | tr '\n' ' ')"
    fi
else
    fail "ld -r failed: $(head -2 "$work/r.log" | tr '\n' ' ')"
fi

# Only the measured form is accepted: relocation 107 at descriptor + 4,
# inside the section, symbol 0, addend 0.  Anything else is refused with a
# diagnostic (an out-of-range offset once wrote past the section).
bad_form() {   # NAME ASSEMBLY-FOR-.opd
    local name=$1 body=$2
    printf '	.section ".text","ax"
	.align 2
.L.bf:
	blr
	.section ".opd","aw"
	.align 2
	.globl bf
bf:
%s
' "$body" > "$work/bf-$name.s"
    if ! "$as" -a64 -o "$work/bf-$name.o" "$work/bf-$name.s" 2> "$work/bf-$name.as"; then
        fail "bad form $name: fixture did not assemble: $(head -1 "$work/bf-$name.as")"; return
    fi
    set_flags "$work/bf-$name.o" 0x1000000
    local rc=0; "$ld" -o "$work/bf-$name.out" "$work/ours.o" "$work/bf-$name.o" > "$work/bf-$name.log" 2>&1 || rc=$?
    if [ $rc -ne 0 ] && [ $rc -lt 128 ] && grep -q 'unsupported Lv-2 descriptor TOC relocation' "$work/bf-$name.log"; then
        ok "bad form $name refused with a diagnostic"
    else
        fail "bad form $name: rc=$rc: $(head -2 "$work/bf-$name.log" | tr '
' ' ')"
    fi
}
bad_form offset0 $'	.reloc ., R_PPC64_TLSGD, 0
	.long 0
	.long .L.bf'
bad_form past-end $'	.long .L.bf
	.long 0
	.reloc 8, R_PPC64_TLSGD, 0'
bad_form addend $'	.long .L.bf
	.reloc ., R_PPC64_TLSGD, 4
	.long 0'

# An object with an unknown e_flags bit is still refused.
cp "$work/lv2.o" "$work/lv2-bad.o"; set_flags "$work/lv2-bad.o" 0x2000000
if "$ld" -o "$work/bad.out" "$work/ours.o" "$work/lv2-bad.o" > "$work/bad.log" 2>&1; then
    fail "e_flags 0x2000000 was accepted"
else
    grep -q 'unknown e_flags' "$work/bad.log" && ok "e_flags 0x2000000 still refused (unknown e_flags)" \
        || fail "e_flags 0x2000000 refused for another reason: $(head -1 "$work/bad.log")"
fi

# Every row must have run: a check that errors out must not pass silently.
[ $n_ok -eq 10 ] || fail "expected 10 ok rows, got $n_ok"
[ $status -eq 0 ] && echo "cellos-object-link-test: PASS" || echo "cellos-object-link-test: FAIL"
exit $status
