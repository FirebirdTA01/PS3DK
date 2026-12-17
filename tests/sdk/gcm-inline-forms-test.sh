#!/usr/bin/env bash
# <cell/gcm/gcm_command_inline.h>: the Inline / UnsafeInline spellings.
#
# generation  G1 gen-gcm-context-cpp.py --check is clean;
#             G2 two consecutive regenerations in a copy of the tree are
#                identical, and equal to the committed headers;
#             G3 a planted function in BOTH generated headers is not read
#                back (the generator never collects its own output);
#             G4 the declaration parser finds back-to-back declarations,
#                declarations after a preprocessor line and inside
#                extern "C" { } (the parser bug found in PR A);
#             G5 the fallback map equals tests/sdk/gcm-inline-fallbacks.txt;
#             G6 every signature is classified (an unknown parameter type
#                fails generation; cellGcmSetupContextData runs as SETUP);
#             G7 the totals reconcile: signatures x 6 = routes = executed +
#                compile-only (the PPU-only commands);
#             G8 control: a planted command with an unhandled parameter type
#                makes generation fail.
# The host run must execute exactly the executed count of G7.
# compile     C and C++ of every generated form (calls_c.inc, cases.inc):
#             host always; PPU ILP32 and LP64 and SPU when $PS3DEV has the
#             cross compilers (SKIP otherwise); C++ also with `using
#             namespace cell::Gcm::Inline` and with <cell/gcm.h> included
#             after another GCM header.
# execution   the host harness (gcm-inline-forms-host.cpp) against the real
#             emitters, built as the SDK builds them.
# Totals are reported per part.
#
# usage: gcm-inline-forms-test.sh [ROOT]
set -u
root="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)}"
here="$root/tests/sdk"
cc=${CC:-cc}; cxx=${CXX:-c++}
work=$(mktemp -d "${TMPDIR:-/tmp}/gcm-inline-forms.XXXXXX") || exit 2
trap 'rm -rf "${work:?}"' EXIT
gp=0; gf=0; cp_=0; cf=0; ep=0; ef=0
ok()  { echo "  PASS $2"; eval "$1=\$(( $1 + 1 ))"; }
bad() { echo "  FAIL $2"; eval "$1=\$(( $1 + 1 ))"; }
gen="$root/scripts/gen-gcm-context-cpp.py"
OUTS="cell/gcm/gcm_command_cpp_explicit.h cell/gcm/gcm_command_inline.h"

echo "== generation"
python3 -I "$gen" --check > "$work/check.log" 2>&1 && ok gp "G1 --check clean" || { bad gf "G1 --check"; cat "$work/check.log"; }

copy="$work/tree"; mkdir -p "$copy/scripts" "$copy/sdk"
cp "$gen" "$copy/scripts/"; cp -R "$root/sdk/include" "$copy/sdk/"
python3 -I "$copy/scripts/gen-gcm-context-cpp.py" > /dev/null
mkdir -p "$work/r1"; for f in $OUTS; do cp "$copy/sdk/include/$f" "$work/r1/$(basename "$f")"; done
python3 -I "$copy/scripts/gen-gcm-context-cpp.py" > /dev/null
same=1
for f in $OUTS; do
    cmp -s "$work/r1/$(basename "$f")" "$copy/sdk/include/$f" || same=0
    cmp -s "$root/sdk/include/$f" "$copy/sdk/include/$f" || same=0
done
[ $same = 1 ] && ok gp "G2 two regenerations identical and equal to the committed headers" || bad gf "G2 regeneration differs"

for f in $OUTS; do
    printf '\nstatic inline void cellGcmPlantedProbe(CellGcmContextData *thisContext, uint32_t value) { (void)thisContext; (void)value; }\nvoid cellGcmPlantedDecl(CellGcmContextData *context, uint32_t value);\n' >> "$copy/sdk/include/$f"
done
python3 -I "$copy/scripts/gen-gcm-context-cpp.py" > /dev/null
if grep -q 'cellGcmPlanted' "$copy/sdk/include/cell/gcm/gcm_command_inline.h" "$copy/sdk/include/cell/gcm/gcm_command_cpp_explicit.h"; then
    bad gf "G3 a planted function in a generated header was collected"
else
    ok gp "G3 the generated headers are not read back"
fi

python3 -I - "$gen" > "$work/g4.log" 2>&1 <<'EOF'
import importlib.util, sys
spec = importlib.util.spec_from_file_location("gen", sys.argv[1])
g = importlib.util.module_from_spec(spec); sys.argv = ["gen"]; spec.loader.exec_module(g)
fx = ("void cellGcmA(CellGcmContextData *c, uint32_t x);\n"
      "void cellGcmB(CellGcmContextData *c);void cellGcmC(CellGcmContextData *c, uint8_t i);\n"
      "#ifndef __SPU__\nuint32_t * cellGcmD(CellGcmContextData *c);\n#endif\n"
      "extern \"C\" {\nint32_t cellGcmE(CellGcmContextData *c, uint32_t n);\n}\n")
d = g.declarations(fx)
names = [x[0] for x in d]
assert names == ["cellGcmA", "cellGcmB", "cellGcmC", "cellGcmD", "cellGcmE"], names
for name, ret, params, pos in d:
    assert fx[pos:pos + len(name)] == name, (name, pos)
assert [x[1] for x in d] == ["void", "void", "void", "uint32_t *", "int32_t"], [x[1] for x in d]
spans = g.ppu_only_spans(fx)
assert [n for n, r, p, pos in d if any(a <= pos < b for a, b in spans)] == ["cellGcmD"]
print("ok")
EOF
grep -qx ok "$work/g4.log" && ok gp "G4 declaration parser fixture (back-to-back, after directives, extern C, PPU-only span)" \
    || { bad gf "G4 declaration parser fixture"; cat "$work/g4.log"; }

if python3 -I "$here/gcm-inline-forms-gen.py" "$root" "$work" > "$work/gen.log"; then
    ok gp "G6 every signature classified: $(cat "$work/gen.log")"
else
    bad gf "G6 forms generator:"; cat "$work/gen.log"
fi
read -r _ ROWS _ ROUTES _ EXECUTED _ COMPILE_ONLY < "$work/totals.txt" 2> /dev/null || ROWS=0
if [ "${ROUTES:-0}" -eq $((ROWS * 6)) ] && [ $((EXECUTED + COMPILE_ONLY)) -eq "${ROUTES:-0}" ] && [ "$ROWS" -gt 0 ]; then
    ok gp "G7 totals reconcile: $ROWS signatures x 6 = $ROUTES routes = $EXECUTED executed + $COMPILE_ONLY compile-only"
else
    bad gf "G7 totals do not reconcile: $(cat "$work/totals.txt" 2> /dev/null)"
fi
# control: a command with a parameter type the generator cannot synthesise
# must fail generation, never be skipped
ctl="$work/ctl"; mkdir -p "$ctl/scripts" "$ctl/sdk"
cp "$gen" "$ctl/scripts/"; cp -R "$root/sdk/include" "$ctl/sdk/"
printf '\nstruct ps3tc_planted_s { int v; };\nstatic inline void cellGcmSetPlantedUnhandled(CellGcmContextData *thisContext, struct ps3tc_planted_s planted) { (void)thisContext; (void)planted; }\n' \
    >> "$ctl/sdk/include/cell/gcm/gcm_command_c.h"
rc=0; python3 -I "$here/gcm-inline-forms-gen.py" "$ctl" "$ctl" > "$ctl/gen.log" 2>&1 || rc=$?
if [ $rc -eq 1 ] && grep -q 'no argument synthesis for: cellGcmSetPlantedUnhandled' "$ctl/gen.log"; then
    ok gp "G8 control: an unhandled parameter type fails generation (exit 1)"
else
    bad gf "G8 control: an unhandled parameter type did not fail generation (exit $rc)"; cat "$ctl/gen.log"
fi
if diff <(grep -v '^#' "$here/gcm-inline-fallbacks.txt") "$work/map.txt" > "$work/map.diff"; then
    ok gp "G5 fallback map = gcm-inline-fallbacks.txt ($(grep -c . "$work/map.txt") signatures, $(grep -vc ' ppu=cellGcm[A-Za-z0-9]*Unsafe ' "$work/map.txt") checked fallbacks on the PPU)"
else
    bad gf "G5 fallback map changed (< pinned, > generated):"; head -10 "$work/map.diff"
fi
echo "gcm-inline-forms generation: $gp passed / $gf failed"

echo "== compile"
calls_c() {  # FILE
    { echo '#include <cell/gcm.h>'; echo 'static CellGcmContextData ctx;';
      echo 'static uint64_t g_blob[2048] __attribute__((aligned(128)));'; echo 'static void *g_outp;'
      echo 'static uint32_t g_setbuf[64] __attribute__((aligned(128)));'
      echo 'static int32_t g_setup_cb(gcmContextData *c, uint32_t n) { (void)c; (void)n; return 0; }'
      echo 'void forms_c(void) {'; cat "$work/calls_c.inc"; echo '}'; } > "$1"
}
calls_cxx() {  # FILE VARIANT
    { if [ "$2" = order ]; then echo '#include <cell/gcm/gcm_enum.h>'; fi
      echo '#include <cell/gcm.h>'
      if [ "$2" = using ]; then echo 'using namespace cell::Gcm::Inline;'; fi
      echo 'static uint64_t g_blob[2048] __attribute__((aligned(128)));'; echo 'static void *g_outp;'
      echo 'static unsigned evals;'
      echo '#define ROUTE_VOID(L, RT, U, T, R) do { CellGcmContextData *ctx = &A; cell::Gcm::Inline::CellGcmContext KI; cell::Gcm::UnsafeInline::CellGcmContext KU; T; R; (void)KI; (void)KU; } while (0)'
      echo '#define ROUTE_VAL ROUTE_VOID'; echo '#define ROUTE_PTR ROUTE_VOID'; echo '#define ROUTE_SETUP ROUTE_VOID'
      echo 'static uint32_t g_setbuf[64] __attribute__((aligned(128)));'
      echo 'static int32_t g_setup_cb(gcmContextData *c, uint32_t n) { (void)c; (void)n; return 0; }'
      echo '#define CTX (++evals, ctx)'
      echo 'static CellGcmContextData A;'
      echo 'void forms_cxx() {'; cat "$work/cases.inc"; echo '}'; } > "$1"
}
calls_c "$work/forms.c"; calls_cxx "$work/forms.cpp" plain; calls_cxx "$work/forms-using.cpp" using; calls_cxx "$work/forms-order.cpp" order
INC="-I$root/sdk/libgcm_cmd/include -I$root/sdk/include"
# host: the PPU view, with the target-only pieces shimmed as the emitter tests do
shim="$work/shim"; mkdir -p "$shim/sys"
printf '#include_next <ppu-types.h>\n#undef ATTRIBUTE_PRXPTR\n#define ATTRIBUTE_PRXPTR\n' > "$shim/ppu-types.h"
: > "$shim/ppc-asm.h"
printf '#define __cntlzw(x) ((x) ? (unsigned)__builtin_clz(x) : 32u)\n' > "$shim/ppu_intrinsics.h"
cat > "$shim/sys/lv2_types.h" <<'EOF'
#define lv2_fn_to_callback_ea lv2_fn_to_callback_ea_target
#include_next <sys/lv2_types.h>
#undef lv2_fn_to_callback_ea
#define lv2_fn_to_callback_ea(fn) ((uintptr_t)(fn))
EOF
# The host's malloc.h declares memalign() otherwise than our stdlib.h.
echo '#include <stdlib.h>' > "$shim/malloc.h"
HINC="-I$shim $INC -I$root/sdk/include/rsx -I$root/sdk/libgcm_cmd/src/rsx_legacy"
try() {  # LABEL COMPILER ARGS...
    local label=$1; shift
    if "$@" > "$work/c.log" 2>&1; then ok cp_ "$label"; else bad cf "$label"; head -8 "$work/c.log"; fi
}
try "host C"                 "$cc"  -std=gnu11 -fsyntax-only -Wall -Wextra -Wno-unused-function $HINC "$work/forms.c"
try "host C++"               "$cxx" -std=c++17 -fsyntax-only -Wall -Wextra -Wno-unused-function $HINC "$work/forms.cpp"
try "host C++ using Inline"  "$cxx" -std=c++17 -fsyntax-only -Wall -Wextra -Wno-unused-function $HINC "$work/forms-using.cpp"
# (the include-order variant runs on the cross compilers: on a glibc host,
#  <malloc.h> clashes with the PS3 memalign declaration a GCM header brings first)
pbin="${PS3DEV:+$PS3DEV/ppu/bin}"; sbin="${PS3DEV:+$PS3DEV/spu/bin}"
tool() { [ -x "$1" ] && { echo "$1"; return; }; [ -x "$1.exe" ] && { echo "$1.exe"; return; }; echo ""; }
pgcc=$(tool "$pbin/powerpc64-ps3-elf-gcc"); pgxx=$(tool "$pbin/powerpc64-ps3-elf-g++")
sgcc=$(tool "$sbin/spu-elf-gcc"); sgxx=$(tool "$sbin/spu-elf-g++")
if [ -n "$pbin" ] && [ -n "$pgcc" ]; then
    for m in "" -mlp64; do
        t=${m:-ilp32}
        try "PPU $t C"   "$pgcc" $m -std=gnu11 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $INC "$work/forms.c"
        try "PPU $t C++" "$pgxx" $m -std=c++17 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $INC "$work/forms.cpp"
        try "PPU $t C++ using Inline"  "$pgxx" $m -std=c++17 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $INC "$work/forms-using.cpp"
        try "PPU $t C++ include order" "$pgxx" $m -std=c++17 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $INC "$work/forms-order.cpp"
    done
else
    echo "  SKIP PPU compiles: no \$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc"
fi
if [ -n "$sbin" ] && [ -n "$sgcc" ]; then
    SINC="-I$root/sdk/include-spu $INC"
    try "SPU C"   "$sgcc" -std=gnu11 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $SINC "$work/forms.c"
    try "SPU C++" "$sgxx" -std=c++17 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $SINC "$work/forms.cpp"
    try "SPU C++ include order" "$sgxx" -std=c++17 -O2 -fsyntax-only -Wall -Wextra -Wno-unused-function $SINC "$work/forms-order.cpp"
else
    echo "  SKIP SPU compiles: no \$PS3DEV/spu/bin/spu-elf-gcc"
fi
echo "gcm-inline-forms compile: $cp_ passed / $cf failed"

echo "== execution (host)"
src="$root/sdk/libgcm_cmd/src"
built=1
"$cc" -std=gnu11 -O2 -w -ffunction-sections -fdata-sections $HINC -DLIBRSX_INTERNAL -c "$src/rsx_legacy/commands.c" -o "$work/commands.o" || built=0
"$cc" -std=gnu11 -O2 -w -ffunction-sections -fdata-sections $HINC -c "$src/gcm_rsx_wrappers.c" -o "$work/wrappers.o" || built=0
"$cc" -std=gnu11 -O2 -w $HINC -c "$src/gcm_state_link.c" -o "$work/link.o" || built=0
"$cc" -std=gnu11 -O2 -w $HINC -c "$src/gcm_cg.c" -o "$work/cg.o" || built=0
"$cc" -std=gnu11 -O2 -w $HINC -c "$src/rsx_legacy/fragment_program.c" -o "$work/fp.o" || built=0
"$cc" -std=gnu11 -O2 -w $HINC -c "$src/rsx_legacy/vertex_program.c" -o "$work/vp.o" || built=0
"$cxx" -std=c++17 -O1 -Wall -Wextra -Wno-unused-function $HINC -I"$work" -c "$here/gcm-inline-forms-host.cpp" -o "$work/host.o" || built=0
if [ $built = 1 ] && "$cxx" -Wl,--gc-sections "$work/host.o" "$work/link.o" "$work/wrappers.o" "$work/commands.o" "$work/cg.o" "$work/fp.o" "$work/vp.o" -o "$work/host" 2> "$work/ld.log"; then
    if "$work/host" > "$work/host.log" 2>&1; then
        ran=$(sed -n 's/^gcm-inline-forms host: routes \([0-9]*\),.*/\1/p' "$work/host.log")
        if [ "${ran:-0}" -eq "${EXECUTED:-x}" ] 2> /dev/null; then
            ok ep "$(grep 'routes' "$work/host.log") = the $EXECUTED executable routes generated"
        else
            bad ef "host harness ran ${ran:-?} routes, generation counted ${EXECUTED:-?} executable"
        fi
    else
        bad ef "host harness:"; head -45 "$work/host.log"
    fi
else
    bad ef "host harness build"; head -10 "$work/ld.log" 2> /dev/null
fi
echo "gcm-inline-forms execution: $ep passed / $ef failed"

[ $((gf + cf + ef)) -eq 0 ] && [ $gp -gt 0 ] && [ $ep -gt 0 ] && { echo "gcm-inline-forms-test: PASS"; exit 0; }
echo "gcm-inline-forms-test: FAIL"; exit 1
