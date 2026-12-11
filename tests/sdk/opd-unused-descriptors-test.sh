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

[ $status -eq 0 ] && echo "opd-unused-descriptors: PASS" || echo "opd-unused-descriptors: FAIL"
exit $status
