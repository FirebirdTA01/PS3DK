#!/usr/bin/env bash
# Build the ps3dk-run hook as a library for Makefile builds (PSL1GHT ppu_rules).
#
#   tools/ps3dk-run/build-make-hook.sh <out-dir>
#
# Writes <out-dir>/libps3dk_run_hook.a (ILP32) and <out-dir>/lp64/libps3dk_run_hook.a
# (LP64: the data model of PSL1GHT-mode builds) and prints the make argument
# that links the hook into an unmodified PSL1GHT Makefile build:
#
#   make PS3DK_PPU_LINK_EXTRA="-Wl,--wrap=main,--wrap=sysProcessExit,--wrap=sys_process_exit,-u,__wrap_sysProcessExit,-u,__wrap_sys_process_exit -L<out-dir>/lp64 -lps3dk_run_hook -lnet -lsysmodule_stub"
#
# PS3DK_PPU_LINK_EXTRA is appended to every PPU link by the SDK's ppu_rules and
# never reaches SPU links.  --wrap=main sends the startup code's call to the
# hook (hook/hook_wrap_main.c), which then runs the program's own main.
# Uses $PS3DEV's powerpc64-ps3-elf-gcc / -ar (or PPU_CC / PPU_AR).
set -euo pipefail
out=${1:?usage: build-make-hook.sh <out-dir>}
mkdir -p "$out" && out=$(cd "$out" && pwd)   # absolute: make runs in other directories
here=$(cd "$(dirname "$0")" && pwd)
cc=${PPU_CC:-${PS3DEV:?set PS3DEV}/ppu/bin/powerpc64-ps3-elf-gcc}
ar=${PPU_AR:-${PS3DEV}/ppu/bin/powerpc64-ps3-elf-ar}
srcs=("$here/hook/ps3dk_run_hook.c" "$here/hook/hook_wrap_main.c" "$here/hook/ps3dk_run_exit.c" "$here/common/prn_hmac.c"
      "$here/common/prn_net.c" "$here/common/prn_sha256.c")
for abi in ilp32 lp64; do
    dir=$out; flags=()
    if [ $abi = lp64 ]; then dir=$out/lp64; flags=(-mlp64); fi
    mkdir -p "$dir/obj"
    objs=()
    for s in "${srcs[@]}"; do
        o="$dir/obj/$(basename "${s%.c}").o"
        "$cc" "${flags[@]}" -O2 -Wall -ffile-prefix-map="$here"=. \
            -I"$here/hook" -I"$here/common" -c "$s" -o "$o"
        objs+=("$o")
    done
    rm -f "$dir/libps3dk_run_hook.a"
    "$ar" rcsD "$dir/libps3dk_run_hook.a" "${objs[@]}"
    echo "built $dir/libps3dk_run_hook.a ($abi)"
done
echo "link it with:"
wrap="-Wl,--wrap=main,--wrap=sysProcessExit,--wrap=sys_process_exit,-u,__wrap_sysProcessExit,-u,__wrap_sys_process_exit"
echo "  make PS3DK_PPU_LINK_EXTRA=\"$wrap -L$out/lp64 -lps3dk_run_hook -lnet -lsysmodule_stub\"   # PSL1GHT mode (LP64)"
echo "  make PS3DK_PPU_LINK_EXTRA=\"$wrap -L$out -lps3dk_run_hook -lnet -lsysmodule_stub\"        # ILP32 (-mno-psl1ght)"
