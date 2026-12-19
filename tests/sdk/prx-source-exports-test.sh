#!/usr/bin/env bash
# A module that declares its exports in source (SYS_LIB_DECLARE, SYS_LIB_EXPORT,
# SYS_LIB_EXPORT_VAR): links two sources, runs prx-gen and reads the export
# table back from the module.  Also checks that mistakes are refused.
#
# usage: prx-source-exports-test.sh [--ps3dev DIR] [--prx-gen FILE]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; gen="${PRX_GEN:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --prx-gen) gen="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--prx-gen FILE]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "prx-source-exports: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
[ -n "$gen" ] || gen="$ps3dev/bin/prx-gen"
lib=
for d in "${PS3DK:-}/ppu/lib" "$ps3dev/ps3dk/ppu/lib" "$ps3dev/ppu/lib"; do
    [ -f "$d/lv2-prx-crt.o" ] && { lib=$d; break; }
done
[ -n "$lib" ] || { echo "prx-source-exports: FAIL: no lv2-prx-crt.o under $ps3dev"; exit 1; }
py=$(command -v python3 || command -v python)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
bad=0

cat > "$work/a.c" <<'C'
#include <sys/prx.h>
#include <sys/moduleexport.h>
SYS_MODULE_INFO(probemod, 0, 1, 2);
SYS_MODULE_START(st);
SYS_LIB_DECLARE(liba, SYS_LIB_AUTO_EXPORT);
SYS_LIB_DECLARE(liba_b, SYS_LIB_AUTO_EXPORT | SYS_LIB_WEAK_IMPORT);
SYS_LIB_EXPORT_VAR(va1, liba);
SYS_LIB_EXPORT(fa1, liba);
SYS_LIB_EXPORT(fb1, liba_b);
#ifdef TWICE
SYS_LIB_EXPORT(fa1, liba);
#endif
#ifdef NO_LIBRARY
SYS_LIB_EXPORT(fb1, libmissing);
#endif
int va1 = 7;
int fa1(void) { return 1; }
int fb1(void) { return 3; }
int st(size_t args, void *argp) { (void)args; (void)argp; return SYS_PRX_RESIDENT; }
C
cat > "$work/b.cpp" <<'C'
#include <sys/moduleexport.h>
SYS_LIB_EXPORT(fa2, liba);
extern "C" int fa2(void) { return 2; }
C

link() {  # ABI-flag OUTPUT LINKER-SCRIPT [-D...]
    local abi=$1 out=$2 script=$3; shift 3
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc" $abi -std=gnu11 -O2 -Wall -Wextra -Werror "$@" \
        -I"$root/sdk/include" -c "$work/a.c" -o "$work/a.o" &&
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-g++" $abi -std=gnu++98 -O2 -Wall -Wextra -Werror \
        -I"$root/sdk/include" -c "$work/b.cpp" -o "$work/b.o" &&
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc" $abi "-specs=$lib/lv2-prx.specs" -nostartfiles \
        -Wl,-q -Wl,--gc-sections "-Wl,-T,$script" "$work/a.o" "$work/b.o" \
        "$lib/lv2-prx-crt.o" "-L$lib" -llv2prx -o "$out"
}

cat > "$work/read.py" <<'P'
import struct, sys
d = open(sys.argv[1], 'rb').read()
ph, n = struct.unpack_from('>Q', d, 32)[0], struct.unpack_from('>H', d, 56)[0]
segs = [struct.unpack_from('>IIQQQQQQ', d, ph + 56 * i) for i in range(n)]
loads = [p for p in segs if p[0] == 1]
def at(v):
    return next(p[2] + v - p[3] for p in loads if p[3] <= v < p[3] + p[5])
start, end = struct.unpack_from('>2I', d, segs[0][4] + 0x24)
for a in range(start, end, 28):
    r = struct.unpack_from('>BBHHHHHBBHIII', d, at(a))
    if r[3] & 0x8000:
        continue
    name = d[at(r[10]):].split(b'\0')[0].decode()
    k = r[4] + r[5]
    nids = struct.unpack_from('>%dI' % k, d, at(r[11]))
    addrs = struct.unpack_from('>%dI' % k, d, at(r[12]))
    assert r[0] == 28 and r[2] == 1 and len(set(addrs)) == k and all(addrs)
    print(name, hex(r[3]), 'func', r[4], 'var', r[5], *['%08x' % x for x in nids])
P
want="liba 0x1 func 2 var 1 01b07d73 ec8d32e7 aa524c2d
liba_b 0x9 func 1 var 0 b56d4e4e"
yaml="exports:
  - name: fa1
    nid: '0x01b07d73'
  - name: fa2
    nid: '0xec8d32e7'
  - name: va1
    nid: '0xaa524c2d'
    kind: variable"
for abi in "" -mlp64; do
    if ! link "$abi" "$work/m.elf" "$root/runtime/lv2/crt/lv2-prx.ld" ||
       ! "$gen" build "$work/m.elf" -o "$work/m.prx" > "$work/log" 2>&1 ||
       ! "$gen" check "$work/m.prx" >> "$work/log" 2>&1; then
        echo "prx-source-exports: FAIL build ${abi:-ilp32}"; cat "$work/log" 2>/dev/null; bad=1; continue
    fi
    got=$("$py" "$work/read.py" "$work/m.prx" | tr -d '\r')
    if [ "$got" = "$want" ]; then echo "prx-source-exports: ok   export table ${abi:-ilp32}"
    else echo "prx-source-exports: FAIL export table ${abi:-ilp32}:"; echo "$got"; bad=1; fi
    got=$("$gen" exports "$work/m.prx" --library liba | tr -d '\r' | sed -n '/^exports:/,$p')
    if [ "$got" = "$yaml" ]; then echo "prx-source-exports: ok   YAML from the module ${abi:-ilp32}"
    else echo "prx-source-exports: FAIL YAML from the module ${abi:-ilp32}:"; echo "$got"; bad=1; fi
done

refused() {  # LABEL TEXT
    if "$gen" build "$work/r.elf" -o "$work/r.prx" > "$work/log" 2>&1; then
        echo "prx-source-exports: FAIL accepted: $1"; bad=1
    elif grep -q "$2" "$work/log"; then echo "prx-source-exports: ok   refused: $1"
    else echo "prx-source-exports: FAIL wrong message for: $1"; cat "$work/log"; bad=1; fi
}
link "" "$work/r.elf" "$root/runtime/lv2/crt/lv2-prx.ld" -DTWICE && refused "the same export twice" "more than once" || bad=1
link "" "$work/r.elf" "$root/runtime/lv2/crt/lv2-prx.ld" -DNO_LIBRARY && refused "an undeclared library" "no source has SYS_LIB_DECLARE" || bad=1
sed 's/SORT_BY_NAME(\(\.rodata\.sceExport[A-Za-z]*\.\*\))/\1/' "$root/runtime/lv2/crt/lv2-prx.ld" > "$work/unsorted.ld"
cmp -s "$work/unsorted.ld" "$root/runtime/lv2/crt/lv2-prx.ld" && { echo "prx-source-exports: FAIL the unsorted control changed nothing"; bad=1; }
link "" "$work/r.elf" "$work/unsorted.ld" && refused "a linker script that does not sort the tables" "not in one piece" || bad=1
[ $bad -eq 0 ] && echo "PASS: prx-source-exports-test" || { echo "FAIL: prx-source-exports-test"; exit 1; }
