#!/usr/bin/env bash
# libPSGL: only the two entry points that read a file may need libfs, each in
# its own object.  A program that uses the Cg or PSGL runtime and loads nothing
# from a file must not have to link libfs.
#
# usage: psgl-file-access-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "psgl-file-access: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t="$ps3dev/ppu/bin/powerpc64-ps3-elf-"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
bad=0; n=0; users=
for abi in "" -mlp64; do
    for src in "$root"/sdk/libPSGL/src/*.c "$root"/sdk/libcgb/src/*.c; do
        name=$(basename "$src" .c); n=$((n + 1))
        if ! "${t}gcc" -std=gnu11 -O2 $abi -w -I"$root/sdk/include" -I"$root/sdk/libPSGL/src" \
                -I"$root/sdk/libcgb/include" -c "$src" -o "$work/o.o" 2> "$work/err"; then
            echo "psgl-file-access: FAIL $name ${abi:-ilp32} does not compile: $(grep -m1 error "$work/err")"; bad=1; continue
        fi
        "${t}nm" -u "$work/o.o" | grep -q ' cellFs' || continue
        users="$users $name"
        case $name in
            cg_program_file) want=cgCreateProgramFromFile ;;
            psgl_shader_library) want=psglLoadShaderLibrary ;;
            *) echo "psgl-file-access: FAIL $name ${abi:-ilp32} needs libfs"; bad=1; continue ;;
        esac
        have=$("${t}nm" -g --defined-only "$work/o.o" | awk '$2 == "T" || $2 == "D" { sub(/^\./, "", $3); print $3 }' | sort -u | tr '\n' ' ')
        [ "$have" = "$want " ] || { echo "psgl-file-access: FAIL $name ${abi:-ilp32} defines $have, not only $want"; bad=1; }
    done
done
[ "$users" = " cg_program_file psgl_shader_library cg_program_file psgl_shader_library" ] ||
    { echo "psgl-file-access: FAIL objects that need libfs:$users"; bad=1; }
[ $bad -eq 0 ] && echo "PASS: psgl-file-access-test ($n objects)" || { echo "FAIL: psgl-file-access-test"; exit 1; }
