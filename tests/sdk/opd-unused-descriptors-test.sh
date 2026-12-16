#!/usr/bin/env bash
# The linker removes the compact .opd descriptors of functions that are not
# part of the link (binutils patch 0010).  Before it, ppc64_elf_edit_opd
# skipped compact (8-byte) descriptors, so the descriptor of every function
# dropped by --gc-sections, and of every C++ inline function whose COMDAT
# copy came from another object, stayed in .opd with an entry address of 0.
# RPCS3 rejects an .opd with such an entry and then finds far fewer
# functions (2-2.6x the memory, 2.3x slower boots).
#
# Links a two-object C++ fixture (unused functions, a static reached only
# through a pointer, an inline function whose address both objects take)
# with and without --gc-sections, in both data models, and checks that
# every descriptor's entry word lies in an executable section, every TOC
# word is the same non-zero value, and no symbol of a removed function is
# left in .opd.
# Control: a copy of the --gc-sections link with one entry word zeroed must
# be rejected with exit 1.
#
# Skips without PS3DEV (CI has no PPU compiler); run it in the release gate.
# usage: opd-unused-descriptors-test.sh [--ps3dev DIR] [-B DIR]
#   -B DIR is passed to the driver, e.g. a directory holding a candidate ld.
set -u
ps3dev="${PS3DEV:-}"; bdir=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        -B) bdir="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [-B DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "opd-unused-descriptors: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
[ -x "$cxx" ] || [ -x "$cxx.exe" ] || { echo "opd-unused-descriptors: FAIL: no compiler at $cxx"; exit 1; }
B=(); [ -n "$bdir" ] && B=("-B$bdir")
py=python3; command -v $py > /dev/null 2>&1 || py=python
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
status=0

cat > "$work/a.cpp" <<'EOF'
inline int twice(int x) { return 2 * x; }
int (*fp_twice_a)(int) = &twice;
int dead_global_a(int x) { return x + 100; }
static int __attribute__((used)) dead_static_a(int x) { return x + 200; }
static int tripled(int x) { return 3 * x; }
int dead_global_b(int x) { return x - 1; }
int (*fp_tripled)(int) = &tripled;
extern int (*fp_twice_b)(int);
int main() { return fp_twice_a(1) + fp_twice_b(2) + fp_tripled(3); }
EOF
cat > "$work/b.cpp" <<'EOF'
inline int twice(int x) { return 2 * x; }
int (*fp_twice_b)(int) = &twice;
int dead_global_c(int x) { return x * 9; }
EOF

cat > "$work/check.py" <<'EOF'
"""check.py ELF [DEAD...]: exit 0 clean, 1 finding, 2 refusal."""
import struct, sys

def refuse(msg):
    print("REFUSE: " + msg)
    sys.exit(2)

path, dead = sys.argv[1], set(sys.argv[2:])
d = open(path, "rb").read()
if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 2:
    refuse("%s is not a big-endian ELF64" % path)
shoff, = struct.unpack_from(">Q", d, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from(">HHH", d, 0x3a)
secs = []
for i in range(shnum):
    f = struct.unpack_from(">IIQQQQIIQQ", d, shoff + i * shentsize)
    secs.append(dict(name=f[0], type=f[1], flags=f[2], addr=f[3], off=f[4],
                     size=f[5], link=f[6], align=f[8]))
def cstr(off):
    return d[off:d.index(b"\0", off)].decode()
for s in secs:
    s["name"] = cstr(secs[shstrndx]["off"] + s["name"])
opds = [s for s in secs if s["name"] == ".opd"]
if len(opds) != 1:
    refuse("%d .opd sections" % len(opds))
opd = opds[0]
if opd["align"] != 4 or opd["size"] % 8 or opd["size"] == 0:
    refuse(".opd is not a compact descriptor array")
code = [(s["addr"], s["addr"] + s["size"]) for s in secs if s["flags"] & 4]
findings = []
tocs = set()
for i in range(opd["size"] // 8):
    entry, toc = struct.unpack_from(">II", d, opd["off"] + i * 8)
    tocs.add(toc)
    if not any(lo <= entry < hi for lo, hi in code):
        findings.append("descriptor %d at 0x%x: entry 0x%x is not in code" % (i, opd["addr"] + i * 8, entry))
if len(tocs) != 1 or 0 in tocs:
    findings.append("TOC words: %s" % sorted(hex(t) for t in tocs))
opd_ndx = secs.index(opd)
for s in secs:
    if s["type"] != 2:  # SHT_SYMTAB
        continue
    for i in range(s["size"] // 24):
        n, info, other, shndx, value, size = struct.unpack_from(">IBBHQQ", d, s["off"] + i * 24)
        name = cstr(secs[s["link"]]["off"] + n)
        if shndx == opd_ndx and any(x in name for x in dead):
            findings.append("symbol %s of a removed function is still in .opd" % name)
for f in findings[:10]:
    print("  " + f)
if len(findings) > 10:
    print("  ... %d findings" % len(findings))
sys.exit(1 if findings else 0)
EOF

dead="dead_global_a dead_global_b dead_global_c"
for abi in "" -mlp64; do
    for gc in yes no; do
        flags=(-O2 -ffunction-sections -fdata-sections); [ -n "$abi" ] && flags+=("$abi")
        ldf=(); [ "$gc" = yes ] && ldf=(-Wl,--gc-sections)
        label="${abi:-ilp32} gc-sections=$gc"
        out="$work/t${abi}-$gc.elf"
        if ! msg=$("$cxx" ${B[@]+"${B[@]}"} "${flags[@]}" "$work/a.cpp" "$work/b.cpp" ${ldf[@]+"${ldf[@]}"} -o "$out" 2>&1); then
            echo "opd-unused-descriptors: FAIL link $label"; printf '%s\n' "$msg" | head -5 | sed 's/^/    /'
            status=1; continue
        fi
        # Without --gc-sections the unused functions stay; only the COMDAT
        # duplicate of twice() goes.
        names=""; [ "$gc" = yes ] && names="$dead"
        if res=$($py "$work/check.py" "$out" $names); then
            echo "opd-unused-descriptors: ok   $label"
        else
            echo "opd-unused-descriptors: FAIL $label"; printf '%s\n' "$res" | sed 's/^/    /'
            status=1
        fi
    done
done

# Control: one entry word zeroed in a copy of the ILP32 --gc-sections link.
src="$work/t-yes.elf"
if [ -f "$src" ]; then
    $py - "$src" "$work/doctored.elf" <<'EOF'
import struct, sys
d = bytearray(open(sys.argv[1], "rb").read())
shoff, = struct.unpack_from(">Q", d, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from(">HHH", d, 0x3a)
strs = struct.unpack_from(">IIQQQQIIQQ", d, shoff + shstrndx * shentsize)[4]
for i in range(shnum):
    f = struct.unpack_from(">IIQQQQIIQQ", d, shoff + i * shentsize)
    if d[strs + f[0]:d.index(b"\0", strs + f[0])] == b".opd":
        struct.pack_into(">I", d, f[4] + 8, 0)
open(sys.argv[2], "wb").write(d)
EOF
    $py "$work/check.py" "$work/doctored.elf" > /dev/null; rc=$?
    if [ $rc -eq 1 ]; then
        echo "opd-unused-descriptors: ok   control: a zeroed entry is caught"
    else
        echo "opd-unused-descriptors: FAIL control: a zeroed entry gave exit $rc"
        status=1
    fi
fi

# A reference to a removed descriptor resolves to 0 and keeps no relocation.
# Three local descriptors, the middle one's code discarded by the linker
# script, referenced from .data and from a debug section.  Its relocation is
# against the .opd section symbol with addend 8: kept as it was, the final
# link wrote 8, and after ld -r the addend named the descriptor of live1, which
# moved into its place.  Checked for a final link, --emit-relocs, and ld -r
# followed by a final link.
cat > "$work/removed.s" <<'EOF'
.section .text.live0,"ax",@progbits
.Llive0: li 3,11
 blr
.section .text.drop,"ax",@progbits
.Ldead: li 3,22
 blr
.section .text.live1,"ax",@progbits
.Llive1: li 3,33
 blr
.section .opd,"aw",@progbits
.balign 4
.type live0,@function
live0: .long .Llive0,.TOC.
.type dead,@function
dead: .long .Ldead,.TOC.
.type live1,@function
live1: .long .Llive1,.TOC.
.section .data.refs,"aw",@progbits
.balign 4
.globl refs
refs: .long live0,dead,live1
.section .debug_opd,"",@progbits
.long live0,dead,live1
EOF
cat > "$work/removed.ld" <<'EOF'
SECTIONS { . = 0x10000; /DISCARD/ : { *(.text.drop) } .text : { *(.text*) } .opd : { *(.opd) } .data : { *(.data*) } .debug_opd 0 : { *(.debug_opd) } }
EOF
cat > "$work/removed.py" <<'EOF'
"""removed.py ELF [--relocs]: refs and .debug_opd name live0, 0, live1.
With --relocs, also no relocation is left at the reference to dead."""
import struct, sys

d = open(sys.argv[1], "rb").read()
want_relocs = "--relocs" in sys.argv[2:]
shoff, = struct.unpack_from(">Q", d, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from(">HHH", d, 0x3a)
secs = [struct.unpack_from(">IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)]
def cstr(off):
    return d[off:d.index(b"\0", off)].decode()
names = [cstr(secs[shstrndx][4] + s[0]) for s in secs]
def sec(name):
    return secs[names.index(name)] if name in names else None
opd, data, dbg = sec(".opd"), sec(".data"), sec(".debug_opd")
if opd is None or data is None or dbg is None:
    print("  missing .opd, .data or .debug_opd")
    sys.exit(1)
findings = []
if opd[5] != 16:
    findings.append(".opd is %d bytes, want 16 (two descriptors)" % opd[5])
want = [opd[3], 0, opd[3] + 8]
refs = list(struct.unpack_from(">III", d, data[4]))
if refs != want:
    findings.append("refs = %s, want %s" % ([hex(x) for x in refs], [hex(x) for x in want]))
debug = list(struct.unpack_from(">III", d, dbg[4]))
if debug != want:
    findings.append(".debug_opd = %s, want %s" % ([hex(x) for x in debug], [hex(x) for x in want]))
if want_relocs:
    rela = sec(".rela.data")
    if rela is None:
        findings.append("no .rela.data with --emit-relocs")
    else:
        for i in range(rela[5] // 24):
            off, info, addend = struct.unpack_from(">QQq", d, rela[4] + i * 24)
            if off == data[3] + 4 and (info & 0xffffffff) != 0:
                findings.append("relocation type %d, addend %d left at the reference to dead"
                                % (info & 0xffffffff, addend))
for f in findings:
    print("  " + f)
sys.exit(1 if findings else 0)
EOF
# ld runs directly: the driver adds lv2.ld, which would take the place of
# this script.  -B DIR names the candidate ld, as for the links above.
ld="$ps3dev/ppu/bin/powerpc64-ps3-elf-ld"; [ -n "$bdir" ] && ld="$bdir/ld"
for abi in "" -mlp64; do
    label="${abi:-ilp32}"
    m=(); [ -n "$abi" ] && m=("$abi")
    if ! msg=$("$cxx" ${m[@]+"${m[@]}"} -c -x assembler "$work/removed.s" -o "$work/removed$abi.o" 2>&1); then
        echo "opd-unused-descriptors: FAIL assemble removed-descriptor case $label"; printf '%s\n' "$msg" | head -5 | sed 's/^/    /'
        status=1; continue
    fi
    for mode in final emit-relocs ld-r; do
        out="$work/removed$abi-$mode.elf"; chk=()
        case $mode in
            final) msg=$("$ld" -T "$work/removed.ld" "$work/removed$abi.o" -o "$out" 2>&1) ;;
            emit-relocs) chk=(--relocs)
                msg=$("$ld" -T "$work/removed.ld" --emit-relocs "$work/removed$abi.o" -o "$out" 2>&1) ;;
            ld-r) msg=$("$ld" -r -T "$work/removed.ld" "$work/removed$abi.o" -o "$work/removed$abi-r.o" 2>&1 \
                    && "$ld" -T "$work/removed.ld" "$work/removed$abi-r.o" -o "$out" 2>&1) ;;
        esac
        if [ $? -ne 0 ]; then
            echo "opd-unused-descriptors: FAIL link removed-descriptor $label $mode"; printf '%s\n' "$msg" | head -5 | sed 's/^/    /'
            status=1; continue
        fi
        if res=$($py "$work/removed.py" "$out" ${chk[@]+"${chk[@]}"}); then
            echo "opd-unused-descriptors: ok   removed descriptor resolves to 0, $label $mode"
        else
            echo "opd-unused-descriptors: FAIL removed descriptor, $label $mode"; printf '%s\n' "$res" | sed 's/^/    /'
            status=1
        fi
    done
done

[ $status -eq 0 ] && echo "opd-unused-descriptors: PASS" || echo "opd-unused-descriptors: FAIL"
exit $status
