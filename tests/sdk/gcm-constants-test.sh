#!/usr/bin/env bash
# Compile-time verification for the CELL_GCM_* constant families in
# <cell/gcm/gcm_enum.h> and <cell/gcm/gcm_methods.h>:
#   - pins representative values from every constant group in C99, C++98 and
#     C++17 across ILP32 and LP64 (and SPU when spu-elf-gcc is installed);
#   - verifies every CELL_GCM_* macro in gcm_methods.h expands to an integer
#     constant expression;
#   - verifies predefining CELL_GCM_DISPLAY_MAXID (as <gcm_tool.h> does)
#     triggers no macro redefinition warning.
#
# Skips when neither PS3DEV nor PS3DK (nor --ps3dev) points to a PPU compiler
# (CI has no PPU compiler).
#
# usage: gcm-constants-test.sh [--ps3dev DIR] [--include DIR]... [--no-tree-include]
set -u

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
[ -n "$ps3dev" ] || ps3dev="${PS3DK:-}"
incs=()
no_tree_include=0

while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) incs+=("-I$2"); shift 2 ;;
        --no-tree-include) no_tree_include=1; shift ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]... [--no-tree-include]" >&2; exit 2 ;;
    esac
done

if [ -z "$ps3dev" ]; then
    echo "gcm-constants-test: SKIP (set PS3DEV or PS3DK or --ps3dev)"
    exit 0
fi

find_tool() {
    local sub="$1" base="$2" cand
    for cand in "$ps3dev/$sub/bin/$base" "$ps3dev/$sub/bin/$base.exe"; do
        [ -x "$cand" ] && { printf '%s' "$cand"; return 0; }
    done
    return 1
}

cc=$(find_tool ppu powerpc64-ps3-elf-gcc) || { echo "gcm-constants-test: FAIL: no powerpc64-ps3-elf-gcc under $ps3dev"; exit 1; }
cxx=$(find_tool ppu powerpc64-ps3-elf-g++) || { echo "gcm-constants-test: FAIL: no powerpc64-ps3-elf-g++ under $ps3dev"; exit 1; }

if [ "$no_tree_include" -eq 0 ] && [ ${#incs[@]} -eq 0 ]; then
    incs=("-I$root/sdk/include" "-I$root/sdk/libgcm_cmd/include")
fi

src="$root/tests/sdk/gcm-constants-test.c"
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT

status=0
fail() { echo "gcm-constants-test: FAIL: $*"; status=1; }
ok() { echo "gcm-constants-test: ok   $*"; }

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
            abi_name="${abi_name#-m}"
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

# ---- PPU: pre-defined CELL_GCM_DISPLAY_MAXID (no redefinition under -Werror) ----
log="$work/ppu_predef_maxid.log"
if "$cc" -x c -std=c99 -DCELL_GCM_DISPLAY_MAXID=8 -Wall -Wextra -Werror "${incs[@]}" \
        -c "$src" -o "$work/ppu_predef_maxid.o" > "$log" 2>&1; then
    ok "ppu c -std=c99 ilp32 pre-defined CELL_GCM_DISPLAY_MAXID=8"
else
    first_err=$(grep -m1 -E 'error:' "$log" || head -n 1 "$log")
    fail "ppu c -std=c99 ilp32 pre-defined CELL_GCM_DISPLAY_MAXID=8: $first_err"
fi

# ---- PPU: every macro in gcm_methods.h expands to an integer constant ----
if [ "$no_tree_include" -eq 0 ] && [ -f "$root/sdk/include/cell/gcm/gcm_methods.h" ]; then
    {
        echo '#include <cell/gcm.h>'
        sed -n 's/^#define \(CELL_GCM_[A-Za-z0-9_]*\)[[:space:]].*/extern char chk_\1[((unsigned int)(\1) == (unsigned int)(\1)) ? 1 : -1];/p' \
            "$root/sdk/include/cell/gcm/gcm_methods.h" | tr -d '\r'
    } > "$work/all_methods.c"
    n_methods=$(grep -c '^extern char chk_' "$work/all_methods.c")
    log="$work/all_methods.log"
    if "$cc" -x c -std=c99 -Wall -Wextra -Werror "${incs[@]}" \
            -c "$work/all_methods.c" -o "$work/all_methods.o" > "$log" 2>&1; then
        ok "ppu all $n_methods gcm_methods.h constants expand to integer expressions"
    else
        first_err=$(grep -m1 -E 'error:' "$log" || head -n 1 "$log")
        fail "ppu all_methods: $first_err"
    fi
fi

# ---- SPU: C99, C++98, C++17 when spu-elf-gcc is installed ----
spu_cc=$(find_tool spu spu-elf-gcc || true)
spu_cxx=$(find_tool spu spu-elf-g++ || true)
if [ -n "$spu_cc" ]; then
    spu_incs=()
    if [ "$no_tree_include" -eq 0 ]; then
        spu_incs=("-I$root/sdk/include-spu" "-I$root/sdk/libgcm_cmd/include" "-I$root/sdk/include")
    fi
    for lang in c c++; do
        if [ "$lang" = c ]; then
            drv="$spu_cc"; stds="-std=c99"
        else
            [ -n "$spu_cxx" ] || continue
            drv="$spu_cxx"; stds="-std=c++98 -std=c++17"
        fi
        for std in $stds; do
            label="spu $lang $std"
            obj="$work/spu_${lang}_${std#-std=}.o"
            log="$work/spu_${lang}_${std#-std=}.log"
            if "$drv" -x "$lang" "$std" -Wall -Wextra -Werror "${spu_incs[@]}" \
                    -c "$src" -o "$obj" > "$log" 2>&1; then
                ok "$label"
            else
                first_err=$(grep -m1 -E 'error:' "$log" || head -n 1 "$log")
                fail "$label: $first_err"
            fi
        done
    done
fi

[ "$status" -eq 0 ] && echo "gcm-constants-test: PASS"
exit $status
