#!/usr/bin/env bash
# Both file loaders link without libfs. Keep each in its own archive member.
#
# usage: psgl-file-access-test.sh [--ps3dev DIR]
# The host test always runs. Target checks require PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cc -std=c11 -Wall -Wextra -Werror -I"$root/sdk/libPSGL/src" -I"$root/sdk/include" \
    "$root/tests/sdk/psgl-file-host.c" -o "$work/host" || exit 1
"$work/host" || exit 1

[ -n "$ps3dev" ] || { echo "psgl-file-access: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t="$ps3dev/ppu/bin/powerpc64-ps3-elf-"
bad=0; n=0; loaders=0
cat > "$work/load.c" <<'C'
#include <PSGL/psgl.h>
#include <Cg/cg.h>
#ifdef APP_FS
#include <cell/fs/cell_fs_file_api.h>
#endif
int main(int argc, char **argv)
{
#ifdef APP_FS
    if (argc == 3) return cellFsClose(0);
#endif
    if (argc < 2) return 0;
    psglLoadShaderLibrary(argv[1]);
    return cgCreateProgramFromFile(cgCreateContext(), CG_BINARY, argv[1],
                                   CG_PROFILE_SCE_VP_RSX, 0, 0) ? 0 : 1;
}
C
for abi in "" -mlp64; do
    lib="$ps3dev/ps3dk/ppu/lib"
    [ -z "$abi" ] || lib="$lib/lp64"
    for order in alone before after caller; do
        case $order in
            alone) libs=(-lPSGL) ;;
            before) libs=(-lfs_stub -lPSGL) ;;
            after) libs=(-lPSGL -lfs_stub) ;;
            caller) libs=(-DAPP_FS -lfs_stub -lPSGL) ;;
        esac
        if ! "${t}gcc" $abi -static -I"$ps3dev/ps3dk/ppu/include" "$work/load.c" -L"$lib" \
                "${libs[@]}" -lgcm_cmd -lgcm_sys -lrsx -lsysutil -lm -o "$work/load.elf"; then
            echo "psgl-file-access: FAIL link ${abi:-ilp32} $order"
            bad=1
        fi
    done
    for src in "$root"/sdk/libPSGL/src/*.c "$root"/sdk/libcgb/src/*.c; do
        name=$(basename "$src" .c); n=$((n + 1))
        if ! "${t}gcc" -std=gnu11 -O2 $abi -w -I"$root/sdk/include" -I"$root/sdk/libPSGL/src" \
                -I"$root/sdk/libcgb/include" -c "$src" -o "$work/o.o" 2> "$work/err"; then
            echo "psgl-file-access: FAIL $name ${abi:-ilp32} does not compile: $(grep -m1 error "$work/err")"; bad=1; continue
        fi
        if "${t}nm" -u "$work/o.o" | grep -Eq '[[:space:]][.]?cellFs'; then
            echo "psgl-file-access: FAIL $name ${abi:-ilp32} needs libfs"
            bad=1
        fi
        case $name in
            cg_program_file) want=cgCreateProgramFromFile ;;
            psgl_shader_library) want=psglLoadShaderLibrary ;;
            *) continue ;;
        esac
        loaders=$((loaders + 1))
        have=$("${t}nm" -g --defined-only "$work/o.o" | awk '$2 == "T" || $2 == "D" { sub(/^\./, "", $3); print $3 }' | sort -u | tr '\n' ' ')
        [ "$have" = "$want " ] || { echo "psgl-file-access: FAIL $name ${abi:-ilp32} defines $have, not only $want"; bad=1; }
    done
done
[ "$loaders" = 4 ] || { echo "psgl-file-access: FAIL expected four loader objects"; exit 1; }
[ $bad -eq 0 ] && echo "PASS: psgl-file-access-test ($n objects)" || { echo "FAIL: psgl-file-access-test"; exit 1; }
