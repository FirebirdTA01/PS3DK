#!/usr/bin/env bash
# The scalar vector math headers (sdk/include/vectormath/scalar/{c,cpp}).
#   provenance  every header equals its pinned upstream git blob
#               (vectormath-scalar-manifest.tsv; "crlf" files are compared
#               after turning their LF line endings back into CRLF), and the
#               directory holds exactly the pinned files;
#   install     sdk/Makefile lists every header for the PPU (HEADERS) and for
#               the SPU (SHARED_VECTORMATH_SPU_HEADERS);
#   host        the C checks (pointer and by-value forms) and the C++ checks
#               build with -Wall -Wextra -Werror and pass;
#   target      the same sources compile for the PPU (ILP32, LP64) and the
#               SPU when $PS3DEV has the cross compilers (SKIP otherwise).
# usage: vectormath-scalar-test.sh [ROOT]
set -u
root="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)}"
here="$root/tests/sdk"
dir="$root/sdk/include/vectormath/scalar"
cc=${CC:-cc}; cxx=${CXX:-c++}
work=$(mktemp -d "${TMPDIR:-/tmp}/vectormath-scalar.XXXXXX") || exit 2
trap 'rm -rf "${work:?}"' EXIT
pass=0; fail=0
ok()  { echo "  PASS $*"; pass=$((pass + 1)); }
bad() { echo "  FAIL $*"; fail=$((fail + 1)); }
pinned() { grep -v '^#' "$here/vectormath-scalar-manifest.tsv" | grep -v '^$'; }

echo "== provenance"
n=0; wrong=0
while IFS=$'\t' read -r rel blob form; do
    n=$((n + 1))
    f="$dir/$rel"
    if [ ! -f "$f" ]; then echo "    missing $rel"; wrong=$((wrong + 1)); continue; fi
    if [ "$form" = crlf ]; then
        sed 's/$/\r/' "$f" > "$work/crlf"
        got=$(git hash-object --no-filters "$work/crlf")
    else
        got=$(git hash-object --no-filters "$f")
    fi
    [ "$got" = "$blob" ] || { echo "    $rel: $got, upstream $blob"; wrong=$((wrong + 1)); }
done < <(pinned)
[ $wrong -eq 0 ] && [ $n -gt 0 ] && ok "$n headers equal their upstream blobs" || bad "$wrong of $n headers differ from upstream"
extra=$(cd "$dir" && find . -type f | sed 's#^\./##' | LC_ALL=C sort | comm -23 - <(pinned | cut -f1 | LC_ALL=C sort))
[ -z "$extra" ] && ok "no unpinned file under vectormath/scalar" || bad "unpinned files: $extra"

echo "== install"
mk="$root/sdk/Makefile"
spu_list=$(awk '/^SHARED_VECTORMATH_SPU_HEADERS :=/{on=1; next} on && /^[[:space:]]*$/{exit} on{gsub(/\\/,""); for(i=1;i<=NF;i++) print $i}' "$mk")
miss=0
while IFS=$'\t' read -r rel _ _; do
    h="include/vectormath/scalar/$rel"
    grep -qE "^[[:space:]]+$h[[:space:]]*\\\\?$" "$mk" || { echo "    not in HEADERS: $h"; miss=$((miss + 1)); }
    echo "$spu_list" | grep -qxF "$h" || { echo "    not in SHARED_VECTORMATH_SPU_HEADERS: $h"; miss=$((miss + 1)); }
done < <(pinned)
grep -q 'for h in $(SHARED_SPURS_SPU_HEADERS) $(SHARED_VECTORMATH_SPU_HEADERS); do' "$mk" || { echo "    the shared SPU install loop does not install them"; miss=$((miss + 1)); }
[ $miss -eq 0 ] && ok "every header installs for the PPU and the SPU" || bad "$miss install-list problem(s)"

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

echo "== target"
tool() { [ -x "$1" ] && { echo "$1"; return; }; [ -x "$1.exe" ] && { echo "$1.exe"; return; }; echo ""; }
pgcc=$(tool "${PS3DEV:-/nonexistent}/ppu/bin/powerpc64-ps3-elf-gcc"); pgxx=$(tool "${PS3DEV:-/nonexistent}/ppu/bin/powerpc64-ps3-elf-g++")
sgcc=$(tool "${PS3DEV:-/nonexistent}/spu/bin/spu-elf-gcc"); sgxx=$(tool "${PS3DEV:-/nonexistent}/spu/bin/spu-elf-g++")
try() {  # LABEL COMPILER ARGS...
    local label=$1; shift
    if "$@" > "$work/t.log" 2>&1; then ok "$label"; else bad "$label"; head -6 "$work/t.log"; fi
}
if [ -n "$pgcc" ] && [ -n "$pgxx" ]; then
    for m in "" -mlp64; do
        t=${m:-ilp32}
        try "PPU $t C"   "$pgcc" $m -std=c11 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.c" -o "$work/p.o"
        try "PPU $t C++" "$pgxx" $m -std=c++17 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.cpp" -o "$work/p.o"
    done
else
    echo "  SKIP PPU compiles: no \$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc"
fi
if [ -n "$sgcc" ] && [ -n "$sgxx" ]; then
    try "SPU C"   "$sgcc" -std=c11 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.c" -o "$work/s.o"
    try "SPU C++" "$sgxx" -std=c++17 -O2 -Wall -Wextra -Werror $INC -c "$here/vectormath-scalar-checks.cpp" -o "$work/s.o"
else
    echo "  SKIP SPU compiles: no \$PS3DEV/spu/bin/spu-elf-gcc"
fi

echo "vectormath-scalar-test: $pass passed / $fail failed"
[ $fail -eq 0 ] && [ $pass -gt 0 ]
