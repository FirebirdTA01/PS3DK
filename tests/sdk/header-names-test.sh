#!/usr/bin/env bash
# Compile-time verification for the 2026-12-16 missing-name sweep
# (tests/sdk/header-names-test.c): every name the sweep added or changed is
# pinned to its value, as C99, C++98 and C++17 across ILP32 and LP64, under
# -Wall -Wextra -Werror.  The headers are the PPU ones (some pull the PPU
# thread and socket surface), so this runs against the PPU compiler only.
#
# Self-check: two planted breakages must fail the compile — a name whose
# value is wrong, and a name the headers do not define.  Without the sweep's
# headers the file does not compile either; that check needs the old headers,
# so it runs only when --old-include points at them.
#
# usage: header-names-test.sh [--ps3dev DIR] [--include DIR]... [--old-include DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; incs=(); old_inc=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) incs+=("-I$2"); shift 2 ;;
        --old-include) old_inc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]... [--old-include DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "header-names: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
find_tool() {
    local sub="$1" base="$2" cand
    for cand in "$ps3dev/$sub/bin/$base" "$ps3dev/$sub/bin/$base.exe"; do
        [ -x "$cand" ] && { printf '%s' "$cand"; return 0; }
    done
    return 1
}
cc=$(find_tool ppu powerpc64-ps3-elf-gcc) || { echo "header-names: FAIL: no powerpc64-ps3-elf-gcc under $ps3dev"; exit 1; }
cxx=$(find_tool ppu powerpc64-ps3-elf-g++) || { echo "header-names: FAIL: no powerpc64-ps3-elf-g++ under $ps3dev"; exit 1; }
if [ ${#incs[@]} -eq 0 ]; then
    incs=("-I$root/sdk/include")
fi
src="$root/tests/sdk/header-names-test.c"
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "header-names: FAIL: $*"; status=1; }
ok() { echo "header-names: ok   $*"; }

# ---- PPU: C99, C++98, C++17 x ILP32, LP64 ----
for lang in c c++; do
    if [ "$lang" = c ]; then
        drv="$cc"; stds="-std=c99"
    else
        drv="$cxx"; stds="-std=c++98 -std=c++17"
    fi
    for std in $stds; do
        for abi in "" -mlp64; do
            abi_name="${abi:-ilp32}"
            label="ppu $lang $std $abi_name"
            obj="$work/ppu_${lang}_${std#-std=}_${abi_name}.o"
            log="$work/ppu_${lang}_${std#-std=}_${abi_name}.log"
            if "$drv" -x "$lang" "$std" $abi -Wall -Wextra -Werror "${incs[@]}" \
                    -c "$src" -o "$obj" > "$log" 2>&1; then
                ok "$label"
            else
                first_err=$(grep -m1 -E 'error:' "$log" || head -n 1 "$log")
                fail "$label: $first_err"
            fi
        done
    done
done

# ---- self-check: a wrong value must fail the compile ----
probe="$work/wrong_value.c"
{
    echo '#include <cell/http/error.h>'
    echo 'extern char wrong_value_probe[((unsigned long long)(CELL_HTTPS_ERROR_CERTIFICATE_LOAD) == (unsigned long long)(0x80710a02)) ? 1 : -1];'
} > "$probe"
if ! "$cc" -x c -std=c99 -Wall -Wextra -Werror "${incs[@]}" \
        -c "$probe" -o "$work/wrong_value.o" 2> "$work/wrong_value.err"; then
    ok "self-check: a wrong value fails the compile"
else
    fail "self-check: a wrong value did not fail the compile"
fi

# ---- self-check: an undefined name must fail the compile ----
probe="$work/undefined_name.c"
{
    echo '#include <cell/http/error.h>'
    echo 'extern char undefined_name_probe[((unsigned long long)(CELL_HTTPS_ERROR_TOTALLY_UNDEFINED) == 0) ? 1 : -1];'
} > "$probe"
if ! "$cc" -x c -std=c99 -Wall -Wextra -Werror "${incs[@]}" \
        -c "$probe" -o "$work/undefined_name.o" 2> "$work/undefined_name.err"; then
    ok "self-check: an undefined name fails the compile"
else
    fail "self-check: an undefined name did not fail the compile"
fi

# ---- optional: against the pre-sweep headers the file must not compile ----
if [ -n "$old_inc" ]; then
    if ! "$cc" -x c -std=c99 -Wall -Wextra -Werror -I"$old_inc" \
            -c "$src" -o "$work/old_headers.o" 2> "$work/old_headers.err"; then
        ok "old headers: the file does not compile without the sweep's names"
    else
        fail "old headers: the file compiled against headers without the sweep's names"
    fi
fi

[ "$status" -eq 0 ] && echo "PASS: header-names-test"
exit $status