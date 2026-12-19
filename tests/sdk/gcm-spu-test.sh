#!/usr/bin/env bash
# <cell/gcm_spu.h>: the SPU GCM command surface (libgcm_spu.a).
#
# Host part (any host cc, runs in CI):
#   H1 the SPU view of <cell/gcm.h> (-D__SPU__) offers exactly the names in
#      gcm-spu-supported.txt;
#   H2 every name in gcm-spu-excluded.txt is in the PPU view and absent from
#      the SPU view (so calling it on the SPU is a compile error);
#   H3 SHARED_GCM_SPU_HEADERS in sdk/Makefile is exactly the SPU closure of
#      <cell/gcm.h>, less the C library wrappers and cell/error.h (already
#      shared);
#   self-checks: a planted extra name and a planted missing header must fail.
# Target part (needs spu-elf-gcc: $PS3DEV/spu/bin or PATH; SKIP otherwise):
#   T1 libgcm_spu.a builds from the sources with -Werror;
#   T2 <cell/gcm_spu.h> compiles as C and C++ (-Wall -Wextra, no diagnostics)
#      from a stage holding ONLY what the install puts in spu/include;
#   T3 every supported name is called once; the calls link (split into
#      parts when one program would overflow the 256 KiB local store);
#   T4 every GCM function the SPU view declares links (address-of; the
#      declarations come from gcm-spu-decls.py, checked by host H4);
#   T5 each excluded name is a compile error on the SPU.
# Host and target totals are reported separately.
#
# usage: gcm-spu-test.sh [ROOT]
set -u
root="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)}"
here="$root/tests/sdk"
CC_HOST="${CC:-cc}"
work="$(mktemp -d "${TMPDIR:-/tmp}/gcm-spu-test.XXXXXX")" || exit 2
trap 'rm -rf "${work:?}"' EXIT
hp=0; hf=0; tp=0; tf=0
hpass() { echo "  PASS $*"; hp=$((hp + 1)); }
hfail() { echo "  FAIL $*"; hf=$((hf + 1)); }
tpass() { echo "  PASS $*"; tp=$((tp + 1)); }
tfail() { echo "  FAIL $*"; tf=$((tf + 1)); }
pinned() { grep -v '^#' "$1" | grep -v '^$' | LC_ALL=C sort; }

INC="-I$root/sdk/include-spu -I$root/sdk/libgcm_cmd/include -I$root/sdk/include"
INC_PPU="-I$root/sdk/libgcm_cmd/include -I$root/sdk/include"
# The host view of the SPU headers: the SPU stdlib wrapper ends with
# <spu_intrinsics.h>, which a host compiler does not have; an empty stand-in
# is enough for preprocessing (only names are compared).
mkdir -p "$work/hoststub" && : > "$work/hoststub/spu_intrinsics.h"
INC_HOST_SPU="$INC -I$work/hoststub"
printf '#include <cell/gcm.h>\n' > "$work/g.c"

echo "== host"
if ! "$CC_HOST" -E -D__SPU__ $INC_HOST_SPU "$work/g.c" -o "$work/spu.i" 2> "$work/spu.err"; then
    hfail "preprocess <cell/gcm.h> with -D__SPU__"; head -5 "$work/spu.err"
else
    python3 -I "$here/gcm-spu-calls-gen.py" "$work/spu.i" "$work/names.txt" > /dev/null
    if diff <(LC_ALL=C sort "$work/names.txt") <(pinned "$here/gcm-spu-supported.txt") > "$work/h1.diff"; then
        hpass "H1 SPU surface = gcm-spu-supported.txt ($(grep -c . "$work/names.txt") names)"
    else
        hfail "H1 SPU surface differs from gcm-spu-supported.txt (< headers, > list):"; head -20 "$work/h1.diff"
    fi
    # self-check: a planted extra name must be caught
    { pinned "$here/gcm-spu-supported.txt"; echo cellGcmPlantedName; } | LC_ALL=C sort > "$work/planted.txt"
    if diff -q <(LC_ALL=C sort "$work/names.txt") "$work/planted.txt" > /dev/null; then
        hfail "H1 self-check: a planted name went unnoticed"
    else
        hpass "H1 self-check: a planted name is caught"
    fi
fi

if "$CC_HOST" -E $INC_PPU "$work/g.c" -o "$work/ppu.i" 2> "$work/ppu.err" && [ -s "$work/spu.i" ]; then
    ids() { sed -E 's/^#.*//' "$1" | grep -oE '\bcellGcm[A-Za-z0-9_]+\s*\(' | sed -E 's/\s*\($//' | LC_ALL=C sort -u; }
    ids "$work/ppu.i" > "$work/ppu-ids"; ids "$work/spu.i" > "$work/spu-ids"
    bad=0
    while IFS= read -r n; do
        grep -qxF "$n" "$work/ppu-ids" || { echo "    $n: not in the PPU view"; bad=$((bad + 1)); }
        grep -qxF "$n" "$work/spu-ids" && { echo "    $n: still in the SPU view"; bad=$((bad + 1)); }
    done < <(pinned "$here/gcm-spu-excluded.txt")
    n=$(pinned "$here/gcm-spu-excluded.txt" | grep -c .)
    [ "$bad" -eq 0 ] && [ "$n" -gt 0 ] && hpass "H2 $n PPU-only names absent on the SPU" || hfail "H2 $bad problem(s)"
    # the PPU-only set must be exactly the list (a new PPU-only name is listed on purpose)
    comm -23 "$work/ppu-ids" "$work/spu-ids" > "$work/ppu-only"
    if diff -q "$work/ppu-only" <(pinned "$here/gcm-spu-excluded.txt") > /dev/null; then
        hpass "H2 the PPU-only set is exactly gcm-spu-excluded.txt"
    else
        hfail "H2 PPU-only set differs (< headers, > list):"; diff "$work/ppu-only" <(pinned "$here/gcm-spu-excluded.txt") | head
    fi
else
    hfail "H2 preprocess the PPU view"; head -5 "$work/ppu.err" 2> /dev/null
fi

# H3: the install list against the SPU closure
listed=$(awk '/^SHARED_GCM_SPU_HEADERS :=/{on=1; next} on && /^[[:space:]]*$/{exit} on{gsub(/\\/,""); for(i=1;i<=NF;i++) print $i}' "$root/sdk/Makefile" | LC_ALL=C sort)
if "$CC_HOST" -M -D__SPU__ $INC_HOST_SPU "$work/g.c" > "$work/dep" 2> "$work/dep.err"; then
    tr ' \\' '\n\n' < "$work/dep" | grep -E "^$root/sdk/(include|libgcm_cmd/include)/" | sed "s#^$root/sdk/##" \
        | grep -vxE 'include/(stdio|stdlib|string|stdarg|malloc)\.h|include/sys/.*|include/cell/error\.h' \
        | LC_ALL=C sort -u > "$work/closure"
    if diff <(echo "$listed") "$work/closure" > "$work/h3.diff"; then
        hpass "H3 SHARED_GCM_SPU_HEADERS = the SPU closure ($(grep -c . "$work/closure") headers)"
    else
        hfail "H3 install list differs from the closure (< Makefile, > closure):"; head -10 "$work/h3.diff"
    fi
    if diff -q <(echo "$listed" | grep -v 'rsx/nv40.h') "$work/closure" > /dev/null; then
        hfail "H3 self-check: a dropped header went unnoticed"
    else
        hpass "H3 self-check: a dropped header is caught"
    fi
    if echo "$listed" | grep -qE 'include/(stdio|stdlib|string|stdarg|malloc)\.h|include/sys/'; then
        hfail "H3 a C library wrapper is in the SPU install list"
    else
        hpass "H3 no C library wrapper goes to spu/include"
    fi
else
    hfail "H3 dependency scan"; head -5 "$work/dep.err"
fi
# H4: the declaration extractor T4 uses must find back-to-back declarations
# (a consuming anchor once made it skip every other one, hiding an unlinkable
# declaration)
if python3 -I "$here/gcm-spu-decls.py" --self-test > "$work/h4.log" 2>&1; then
    hpass "H4 $(cat "$work/h4.log" | sed 's/^ok //')"
else
    hfail "H4 $(cat "$work/h4.log")"
fi
echo "gcm-spu host: $hp passed / $hf failed"

echo "== target"
SPUCC=""
for c in "${PS3DEV:+$PS3DEV/spu/bin/spu-elf-gcc}" "$(command -v spu-elf-gcc 2>/dev/null)"; do
    [ -n "$c" ] && [ -x "$c" ] && { SPUCC="$c"; break; }
done
if [ -z "$SPUCC" ]; then
    echo "SKIP target checks: spu-elf-gcc not found (set PS3DEV)"
else
    bin=$(dirname "$SPUCC"); SPUCXX="$bin/spu-elf-g++"; SPUAR="$bin/spu-elf-ar"
    obj="$work/obj"; mkdir -p "$obj"
    F="-O2 -Wall -Wextra -Werror -std=gnu11 -fno-strict-aliasing -ffunction-sections -fdata-sections -Wno-unused-parameter $INC"
    LF="-O2 -Wall -Werror -std=gnu11 -fno-strict-aliasing -ffunction-sections -fdata-sections -Wno-unused-parameter -Wno-implicit-fallthrough $INC -I$root/sdk/include/rsx -DLIBRSX_INTERNAL"
    ok=1
    for b in commands rsx_internal fragment_program vertex_program; do
        "$SPUCC" $LF -c "$root/sdk/libgcm_cmd/src/rsx_legacy/$b.c" -o "$obj/$b.o" || ok=0
    done
    for b in gcm_cg gcm_cg_strip convert_swizzle gcm_rsx_wrappers gcm_state_link; do
        "$SPUCC" $F -c "$root/sdk/libgcm_cmd/src/$b.c" -o "$obj/$b.o" || ok=0
    done
    "$SPUCC" $F -c "$root/sdk/libgcm_spu/src/gcm_spu_setup.c" -o "$obj/gcm_spu_setup.o" || ok=0
    "$SPUAR" rcs "$work/libgcm_spu.a" "$obj"/*.o || ok=0
    [ $ok = 1 ] && tpass "T1 libgcm_spu.a builds ($(ls "$obj" | wc -l) objects, -Werror)" || tfail "T1 library build"

    # the stage: only what the install puts in spu/include
    st="$work/stage"; mkdir -p "$st"
    for h in $listed include/cell/error.h; do
        rel="${h#libgcm_cmd/}"; rel="${rel#include/}"; mkdir -p "$st/$(dirname "$rel")"; cp "$root/sdk/$h" "$st/$rel"
    done
    mkdir -p "$st/cell"; cp "$root/sdk/include-spu/cell/gcm_spu.h" "$st/cell/"; cp "$root/sdk/include-spu/stdlib.h" "$st/"
    printf '#include <cell/gcm_spu.h>\n' > "$work/s.c"; cp "$work/s.c" "$work/s.cpp"
    nc=$("$SPUCC" -fsyntax-only -Wall -Wextra -I"$st" "$work/s.c" 2>&1 | grep -cE 'error|warning')
    nx=$("$SPUCXX" -std=c++17 -fsyntax-only -Wall -Wextra -I"$st" "$work/s.cpp" 2>&1 | grep -cE 'error|warning')
    [ "$nc" = 0 ] && [ "$nx" = 0 ] && tpass "T2 <cell/gcm_spu.h> from the install stage: C and C++ clean" \
        || tfail "T2 diagnostics from the install stage: C $nc, C++ $nx"

    "$SPUCC" -E -I"$st" "$work/s.c" -o "$work/s.i"
    python3 -I "$here/gcm-spu-calls-gen.py" "$work/s.i" "$work/snames.txt" "$work/calls.inc" > /dev/null
    ncalls=$(grep -cE '^    [A-Za-z0-9_]+\(' "$work/calls.inc")
    # One program per 250 calls: one program with every call overflows the
    # 256 KiB local store at link ("exceeds local store range").  Split like
    # T4; every part must link.
    : > "$work/calls.err"
    grep -E '^    [A-Za-z0-9_]+\(' "$work/calls.inc" | split -l 250 - "$work/calls-part."
    t3ok=1; n3parts=0; n3linked=0
    for part in "$work"/calls-part.??; do
        n3parts=$((n3parts + 1))
        { echo '#include <cell/gcm_spu.h>'
          echo 'static uint32_t ring[4096] __attribute__((aligned(128)));'
          echo 'static CellGcmContextData ctx;'
          echo 'static uint64_t g_blob[1024] __attribute__((aligned(128)));'
          echo 'static void *g_ptr;'
          echo 'static void run_all(void) {'
          cat "$part"
          echo '}'
          echo 'int main(void) { cellGcmSetupContextData(&ctx, ring, sizeof(ring), 0); run_all(); return (int)(ctx.current - ctx.begin) & 1; }'
        } > "$part.c"
        if "$SPUCC" -O2 -w -I"$st" "$part.c" "$work/libgcm_spu.a" -o "$part.elf" 2>> "$work/calls.err"; then
            n3linked=$((n3linked + $(grep -cE '^    [A-Za-z0-9_]+\(' "$part")))
        else
            t3ok=0
        fi
    done
    if [ "$t3ok" = 1 ] && [ "$n3linked" -eq "$ncalls" ]; then
        tpass "T3 $ncalls supported calls link ($n3parts programs)"
    else
        tfail "T3 calls link ($n3linked of $ncalls linked):"; grep -E 'undefined|error' "$work/calls.err" | head
    fi

    python3 -I "$here/gcm-spu-decls.py" "$work/s.i" "$work/addr.c" > /dev/null
    ndecl=$(grep -c 'sink = ' "$work/addr.c")
    # One program per 250 names: at -O0 every address-taken static inline is
    # emitted, and a single program for all of them overflows the 256 KiB
    # local store.  Every part must link; the parts cover every name once.
    : > "$work/addr.err"
    grep 'sink = ' "$work/addr.c" | split -l 250 - "$work/addr-part."
    t4ok=1; nparts=0; nlinked=0
    for part in "$work"/addr-part.??; do
        nparts=$((nparts + 1))
        { echo '#include <cell/gcm_spu.h>'; echo 'void *volatile sink;'; echo 'int main(void) {'
          cat "$part"; echo '    return 0; }'; } > "$part.c"
        if "$SPUCC" -O0 -w -I"$st" "$part.c" "$work/libgcm_spu.a" -o "$part.elf" 2>> "$work/addr.err"; then
            nlinked=$((nlinked + $(grep -c 'sink = ' "$part")))
        else
            t4ok=0
        fi
    done
    if [ "$t4ok" = 1 ] && [ "$ndecl" -gt 0 ] && [ "$nlinked" -eq "$ndecl" ]; then
        tpass "T4 all $ndecl declared GCM functions link ($nparts programs)"
    else
        tfail "T4 declared but not linkable ($nlinked of $ndecl linked):"
        grep -oE "undefined reference to \`\w+'" "$work/addr.err" | sort -u | head -20
        grep -m1 "exceeds local store" "$work/addr.err" || true
    fi

    { echo '#include <cell/gcm_spu.h>'; echo 'void *volatile sink;'; echo 'void probe(void) {'
      pinned "$here/gcm-spu-excluded.txt" | sed 's/.*/    sink = (void *)\&&;/'; echo '}'; } > "$work/excl.c"
    nex=$(pinned "$here/gcm-spu-excluded.txt" | grep -c .)
    hit=$("$SPUCC" -fsyntax-only -fmax-errors=0 -I"$st" "$work/excl.c" 2>&1 | grep -oE "'cellGcm\w+' undeclared" | sort -u | grep -c .)
    [ "$hit" = "$nex" ] && tpass "T5 all $nex excluded names are compile errors on the SPU" \
        || tfail "T5 $hit of $nex excluded names are compile errors"
    echo "gcm-spu target: $tp passed / $tf failed"
fi

[ $hf -eq 0 ] && [ $tf -eq 0 ] && [ $hp -gt 0 ] && { echo "gcm-spu-test: PASS"; exit 0; }
echo "gcm-spu-test: FAIL"; exit 1
