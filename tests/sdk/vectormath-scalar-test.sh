#!/usr/bin/env bash
# The scalar vector math headers (sdk/include/vectormath/scalar/{c,cpp}).
#   provenance  every header equals its pinned upstream git blob
#               (vectormath-scalar-provenance.py: verbatim, crlf, or
#               crlf+copy, the one local change to the two C++ helpers), the
#               directory holds only pinned files; control: a tampered copy
#               must fail;
#   install     HEADERS (PPU) and SHARED_VECTORMATH_SPU_HEADERS (SPU), each
#               parsed on its own, name every header, and the shared SPU loop
#               installs the list; controls: a row dropped from either list
#               must be reported;
#   host        the C checks (pointer and by-value forms) and the C++ checks
#               build with -Wall -Wextra -Werror and pass; the two helpers
#               build and pass their copy/assignment checks on their own and
#               with the main header in both include orders;
#   target      the same sources compile for the PPU (ILP32, LP64) and the
#               SPU when $PS3DEV has the cross compilers (SKIP otherwise).
# usage: vectormath-scalar-test.sh [ROOT]
set -u
root="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)}"
here="$root/tests/sdk"
cc=${CC:-cc}; cxx=${CXX:-c++}
work=$(mktemp -d "${TMPDIR:-/tmp}/vectormath-scalar.XXXXXX") || exit 2
trap 'rm -rf "${work:?}"' EXIT
pass=0; fail=0
ok()  { echo "  PASS $*"; pass=$((pass + 1)); }
bad() { echo "  FAIL $*"; fail=$((fail + 1)); }
pinned() { grep -v '^#' "$here/vectormath-scalar-manifest.tsv" | grep -v '^$'; }

echo "== provenance"
if python3 -I "$here/vectormath-scalar-provenance.py" "$root" > "$work/prov.log" 2>&1; then
    ok "$(tail -1 "$work/prov.log")"
else
    bad "provenance:"; cat "$work/prov.log"
fi
# control: one changed byte anywhere else in a helper must be caught
mkdir -p "$work/tamper/tests/sdk" "$work/tamper/sdk/include/vectormath"
cp "$here/vectormath-scalar-manifest.tsv" "$work/tamper/tests/sdk/"
cp -R "$root/sdk/include/vectormath/scalar" "$work/tamper/sdk/include/vectormath/"
t="$work/tamper/sdk/include/vectormath/scalar/cpp/floatInVec.h"
sed -i 's/getAsFloat() const;/getAsFloat()  const;/' "$t"
cmp -s "$t" "$root/sdk/include/vectormath/scalar/cpp/floatInVec.h" && bad "control: the tamper edit changed nothing"
if python3 -I "$here/vectormath-scalar-provenance.py" "$work/tamper" > "$work/tamper.log" 2>&1; then
    bad "control: a tampered floatInVec.h passed provenance"
else
    ok "control: a tampered floatInVec.h is refused"
fi

echo "== install"
mk="$root/sdk/Makefile"
block() {  # VARIABLE: the names listed in that Makefile variable's block
    awk -v v="$1" '$0 ~ "^"v" :?= " {on=1; next} on && /^[[:space:]]*$/ {exit} on {gsub(/\\/, ""); for (i = 1; i <= NF; i++) print $i}' "$mk"
}
check_lists() {  # PPU-LIST SPU-LIST -> prints problems, returns their count
    local miss=0 h
    while IFS=$'\t' read -r rel _ _; do
        h="include/vectormath/scalar/$rel"
        grep -qxF "$h" "$1" || { echo "    not in HEADERS: $h"; miss=$((miss + 1)); }
        grep -qxF "$h" "$2" || { echo "    not in SHARED_VECTORMATH_SPU_HEADERS: $h"; miss=$((miss + 1)); }
    done < <(pinned)
    return $miss
}
block HEADERS > "$work/ppu.list"; block SHARED_VECTORMATH_SPU_HEADERS > "$work/spu.list"
if [ -s "$work/ppu.list" ] && [ -s "$work/spu.list" ] && check_lists "$work/ppu.list" "$work/spu.list"; then
    ok "HEADERS and SHARED_VECTORMATH_SPU_HEADERS each name all $(pinned | grep -c .) headers"
else
    bad "install lists"
fi
grep -q 'for h in $(SHARED_SPURS_SPU_HEADERS) $(SHARED_VECTORMATH_SPU_HEADERS); do' "$mk" \
    && ok "the shared SPU install loop installs SHARED_VECTORMATH_SPU_HEADERS" || bad "the shared SPU loop does not install them"
grep -vxF 'include/vectormath/scalar/cpp/floatInVec.h' "$work/ppu.list" > "$work/ppu-drop.list"
check_lists "$work/ppu-drop.list" "$work/spu.list" > /dev/null && bad "control: a dropped HEADERS row went unnoticed" \
    || ok "control: a dropped HEADERS row is reported"
grep -vxF 'include/vectormath/scalar/c/mat_aos.h' "$work/spu.list" > "$work/spu-drop.list"
check_lists "$work/ppu.list" "$work/spu-drop.list" > /dev/null && bad "control: a dropped SPU row went unnoticed" \
    || ok "control: a dropped SHARED_VECTORMATH_SPU_HEADERS row is reported"

echo "== host"
INC="-I$root/sdk/include/vectormath"
if "$cc" -std=c11 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.c" -o "$work/c.o" 2> "$work/b.log" &&
   "$cxx" -std=c++17 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.cpp" -o "$work/cpp.o" 2>> "$work/b.log" &&
   "$cc" -std=c11 -O2 -Wall -Wextra -Werror -c "$here/vectormath-scalar-main.c" -o "$work/main.o" 2>> "$work/b.log" &&
   "$cxx" "$work/main.o" "$work/c.o" "$work/cpp.o" -lm -o "$work/checks" 2>> "$work/b.log"; then
    if "$work/checks" > "$work/run.log" 2>&1; then ok "$(cat "$work/run.log")"; else bad "host checks:"; cat "$work/run.log"; fi
else
    bad "host build:"; head -10 "$work/b.log"
fi
for o in 1 2 3 4; do
    if "$cxx" -std=c++17 -O2 -Wall -Wextra -Werror $INC -DVMS_ORDER=$o -DVMS_RUN "$here/vectormath-scalar-helpers.cpp" -o "$work/h$o" 2> "$work/h$o.log"; then
        if "$work/h$o" > "$work/h$o.run" 2>&1; then ok "helpers order $o: $(cat "$work/h$o.run")"; else bad "helpers order $o:"; cat "$work/h$o.run"; fi
    else
        bad "helpers order $o build:"; head -6 "$work/h$o.log"
    fi
done

echo "== target"
tool() { [ -x "$1" ] && { echo "$1"; return; }; [ -x "$1.exe" ] && { echo "$1.exe"; return; }; echo ""; }
pgcc=$(tool "${PS3DEV:-/nonexistent}/ppu/bin/powerpc64-ps3-elf-gcc"); pgxx=$(tool "${PS3DEV:-/nonexistent}/ppu/bin/powerpc64-ps3-elf-g++")
sgcc=$(tool "${PS3DEV:-/nonexistent}/spu/bin/spu-elf-gcc"); sgxx=$(tool "${PS3DEV:-/nonexistent}/spu/bin/spu-elf-g++")
try() {  # LABEL COMPILER ARGS...
    local label=$1; shift
    if "$@" > "$work/t.log" 2>&1; then ok "$label"; else bad "$label"; head -6 "$work/t.log"; fi
}
target() {  # LABEL C-COMPILER C++-COMPILER [FLAGS...]
    local label=$1 c=$2 x=$3; shift 3
    try "$label C"   "$c" "$@" -std=c11 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.c" -o "$work/t.o"
    try "$label C++" "$x" "$@" -std=c++17 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.cpp" -o "$work/t.o"
    for o in 1 2 3 4; do
        try "$label helpers order $o" "$x" "$@" -std=c++17 -O2 -Wall -Wextra -Werror $INC -DVMS_ORDER=$o -c "$here/vectormath-scalar-helpers.cpp" -o "$work/t.o"
    done
}
if [ -n "$pgcc" ] && [ -n "$pgxx" ]; then
    target "PPU ilp32" "$pgcc" "$pgxx"
    target "PPU lp64" "$pgcc" "$pgxx" -mlp64
else
    echo "  SKIP PPU compiles: no \$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc"
fi
if [ -n "$sgcc" ] && [ -n "$sgxx" ]; then
    target "SPU" "$sgcc" "$sgxx"
else
    echo "  SKIP SPU compiles: no \$PS3DEV/spu/bin/spu-elf-gcc"
fi

echo "vectormath-scalar-test: $pass passed / $fail failed"
[ $fail -eq 0 ] && [ $pass -gt 0 ]
