#!/usr/bin/env bash
# PS3 Custom Toolchain - build + install the native Lv-2 runtime.
#
# Produces CRT objects that implement the CellOS Lv-2 ABI directly,
# without going through PSL1GHT, plus replaces $PS3DEV/bin/sprxlinker
# with our fork that knows the 64-byte .sys_proc_prx_param layout.
#
# WHY THIS SCRIPT MUST RUN AFTER build-psl1ght.sh
# -----------------------------------------------
# PSL1GHT's `make install` writes its own pre-compact-OPD CRT objects
# into $PS3DEV/ppu/powerpc64-ps3-elf/lib/ (GCC's startfile search root).
# Those files are stale on three axes simultaneously:
#
#   * lv2-sprx.o ships a 40-byte .sys_proc_prx_param.  Modern PS3 Lv-2
#     and RPCS3 require 64 bytes per docs/abi/cellos-lv2-abi-spec.md
#     section 3.  Symptom on a sample built without this override:
#     PSL1GHT's make_self refuses with "elf does not have a prx
#     parameter section.", or — if it doesn't — RPCS3 logs
#     "Segfault reading 0x0 at <host_addr>" during SELF load with PC
#     reported at the ELF's ._start because the loader bails before
#     transferring control.
#
#   * lv2-crti.o emits 24-byte ELFv1 .opd descriptors at section flag
#     "ax".  When that's merged with the compact 8-byte .opd produced
#     by GCC's CELL64LV2 codepath (gcc-16.x/0007-rs6000-...), the
#     binutils edit_opd path leaves a mixed-format .opd whose first
#     entries decode as NULL-entry-EA when read in compact mode, and
#     anything walking via bl-redirect / __init_array dispatch lands
#     at address 0.
#
#   * lv2-crt0.o reads TOC from offset +8 of __start (assumes the
#     24-byte ELFv1 layout).  Compact-OPD has TOC at offset +4.
#
# This script rebuilds $PS3_TOOLCHAIN_ROOT/runtime/lv2/crt/* (our
# spec-correct, compact-OPD sources) into objects that overwrite
# PSL1GHT's stale copies in two places:
#
#   1. $PS3DEV/ppu/powerpc64-ps3-elf/lib/  - GCC's startfile search
#      path (the "%s" suffix in STARTFILE_LV2_SPEC).  This is the
#      one that matters at link time — every sample resolves
#      lv2-crt0.o, lv2-crti.o, lv2-sprx.o, and lv2.ld here.
#   2. $PS3DK/ppu/lib/  - PS3DK library root (mirror for visibility
#      and explicit -B$(PS3DK)/ppu/lib references in samples that
#      want to be picky).
#
# Plus it overwrites $PS3DEV/bin/sprxlinker (and the $PS3DK mirror)
# with the fork from tools/sprx-linker/, since PSL1GHT also reinstalls
# its older sprxlinker — incompatible with the 64-byte
# .sys_proc_prx_param.
#
# Idempotent: re-run with the same git state and it just refreshes
# binaries.  The script is wired into build-psl1ght.sh's tail so a
# clean ./scripts/build-psl1ght.sh leaves a working install — but it
# can also be run standalone if PSL1GHT was reinstalled by hand
# (the symptom of skipping it is documented in build-psl1ght.sh's
# call site).
#
# crt1.c is now native (runtime/lv2/crt/crt1.c) — no PSL1GHT crt
# dependency.  lv2-sprx.o, lv2-crti.o, lv2-crt0.o emitted for both
# ILP32 (default) and LP64 (-mlp64) multilib.  lv2.ld is ABI-invariant.
# Future-proofing: the tipping point that lets us drop this override
# entirely is when PSL1GHT is fully phased out of the toolchain and
# STARTFILE_LV2_SPEC searches under $PS3DK/ppu/lib first.
# Until then, treat this script as a hard prereq for any sample build
# that goes through SELF.
#
#   source ./scripts/env.sh
#   ./scripts/build-runtime-lv2.sh

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# This opt-in path must return before env setup, header installation, or any
# default-runtime writes. It takes explicit compiler/SDK/build/install paths.
if [[ "${1:-}" == --waits-only ]]; then
    shift
    exec python3 "$script_dir/build-prof-wait-runtime.py" "$@"
fi
# shellcheck disable=SC1091
source "$script_dir/env.sh"
# The compiler adds the SDK include directory by default (gcc-16.x patch 0068); building the
# toolchain, the runtime or the SDK itself must never see an installed SDK's headers.
export PS3DK_NO_DEFAULT_INCLUDE=1

say() { printf "[runtime-lv2] %s\n" "$*"; }
die() { printf "[runtime-lv2] ERROR: %s\n" "$*" >&2; exit 1; }

# The host compiler, for the sprxlinker fork built below, before CC names the
# PPU compiler: an exported CC is the caller's host compiler (the release jobs
# set CC="ccache gcc"), and the assignment below would otherwise reach make.
host_cc="${HOST_CC:-${CC:-cc}}"
CC="$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc"
[[ -x "$CC" ]] || die "PPU toolchain not installed. Run scripts/build-ppu-toolchain.sh first."

runtime_src="$PS3_TOOLCHAIN_ROOT/runtime/lv2/crt"
librt_src="${LIBRT_SRC_DIR:-$PS3_TOOLCHAIN_ROOT/runtime/lv2/librt}"
gcc_startfile_dir="$PS3DEV/ppu/powerpc64-ps3-elf/lib"
ps3dk_dir="$PS3DK/ppu/lib"
mkdir -p "$gcc_startfile_dir" "$ps3dk_dir"

# Allow callers / CI to pin the SDK version word; default matches the
# system fixture so RPCS3 / hardware loaders that gate on it accept
# our output.
: "${LV2_SDK_VERSION:=0x00475001}"

# librt is written against OUR SDK headers (sys/memory.h declares
# sys_memory_allocate, sys/lv2_syscall.h the syscall wrappers, ...), and it
# compiles against $PS3DK/ppu/include, so those headers must be installed
# there before librt is built.  On a fresh prefix they are not: this script
# runs at the end of build-psl1ght.sh, before build-sdk.sh --headers-only
# (release CI run 33282807246 failed here after the PSL1GHT fix).  Seed them;
# install-headers is a pure, idempotent copy that build-sdk.sh repeats later.
say "installing SDK headers into \$PS3DK/ppu/include (librt builds against them)"
make -C "$PS3_TOOLCHAIN_ROOT/sdk" install-headers >/dev/null

# Build each CRT artefact for both ILP32 (default) and LP64 (-mlp64)
# multilib variants.  lv2.ld (linker script) is ABI-invariant; install
# one copy per tree for explicitness.
for abi_flag in "" "-mlp64"; do
    if [[ -z "$abi_flag" ]]; then
        abi_subdir=""
        abi_label="ILP32"
    else
        abi_subdir="lp64"
        abi_label="LP64"
    fi

    install_gcc="$gcc_startfile_dir/$abi_subdir"
    install_ps3dk="$ps3dk_dir/$abi_subdir"
    mkdir -p "$install_gcc" "$install_ps3dk"

    say "building lv2-sprx.o ($abi_label, LV2_SDK_VERSION=$LV2_SDK_VERSION)"
    "$CC" -c $abi_flag \
        "-DLV2_SDK_VERSION=$LV2_SDK_VERSION" \
        -o "$install_gcc/lv2-sprx.o" \
        "$runtime_src/lv2-sprx.S"
    cp -f "$install_gcc/lv2-sprx.o" "$install_ps3dk/lv2-sprx.o"

    say "building lv2-crti.o ($abi_label, compact-OPD _init/_fini)"
    "$CC" -c $abi_flag \
        -mcpu=cell -mregnames -D__ASSEMBLY__ -Wa,-mcell \
        -o "$install_gcc/lv2-crti.o" \
        "$runtime_src/lv2-crti.S"
    cp -f "$install_gcc/lv2-crti.o" "$install_ps3dk/lv2-crti.o"

    # lv2-crt0.o = crt0.S (compact __start descriptor) + native
    # crt1.c (libsysbase syscall-table wiring), merged with ld -r.
    # Fall back to PSL1GHT's pre-built crt1.o only if the native
    # compile fails and we're building ILP32.
    say "building lv2-crt0.o ($abi_label, compact-OPD __start + native crt1.c)"
    "$CC" -c $abi_flag \
        -mcpu=cell -mregnames -D__ASSEMBLY__ -Wa,-mcell \
        -o "$install_gcc/crt0.o" \
        "$runtime_src/crt0.S"

    if "$CC" -c $abi_flag -mcpu=cell \
        -o "$install_gcc/crt1.o" \
        "$runtime_src/crt1.c"; then
        : # native crt1.c compiled
    elif [[ -z "$abi_flag" ]]; then
        say "WARNING: native crt1.c failed, using PSL1GHT crt1.o fallback (ILP32)"
        psl1ght_crt1="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT/ppu/crt/ppu/crt1.o"
        [[ -f "$psl1ght_crt1" ]] \
            || die "native crt1.c failed and PSL1GHT crt1.o not found"
        cp -f "$psl1ght_crt1" "$install_gcc/crt1.o"
    else
        die "native crt1.c failed to compile under -mlp64 (no LP64 fallback)"
    fi

    "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ld" -r \
        "$install_gcc/crt0.o" "$install_gcc/crt1.o" \
        -o "$install_gcc/lv2-crt0.o"
    cp -f "$install_gcc/lv2-crt0.o" "$install_ps3dk/lv2-crt0.o"

    say "installing lv2.ld ($abi_label)"
    install -m 644 "$runtime_src/lv2.ld" "$install_gcc/lv2.ld"
    install -m 644 "$runtime_src/lv2.ld" "$install_ps3dk/lv2.ld"

    # PRX (relocatable module) link set: crt object, linker script and the
    # gcc specs override that drops the executable-only `-T lv2.ld' the
    # LINK_START_LV2_SPEC injects.  Consumed by ps3_add_prx
    # (cmake/ps3-self.cmake); post-processed by tools/prx-gen.  See
    # docs/design/sprx-generation.md.
    say "building lv2-prx-crt.o ($abi_label, module-info block + management record)"
    "$CC" -c $abi_flag -mcpu=cell \
        -o "$install_gcc/lv2-prx-crt.o" \
        "$runtime_src/lv2-prx.S"
    cp -f "$install_gcc/lv2-prx-crt.o" "$install_ps3dk/lv2-prx-crt.o"
    install -m 644 "$runtime_src/lv2-prx.ld"    "$install_gcc/lv2-prx.ld"
    install -m 644 "$runtime_src/lv2-prx.ld"    "$install_ps3dk/lv2-prx.ld"
    install -m 644 "$runtime_src/lv2-prx.specs" "$install_gcc/lv2-prx.specs"
    install -m 644 "$runtime_src/lv2-prx.specs" "$install_ps3dk/lv2-prx.specs"

    # liblv2prx.a: a module's sys_ppu_thread_create / sys_ppu_thread_exit,
    # with no TLS and no heap (librt's pair is TLS-based and cannot link into
    # a module).  lv2-prx.specs links it ahead of librt.  Per ABI: it holds
    # pointers.
    say "building liblv2prx.a ($abi_label, module thread create/exit)"
    prx_work="${LIBRT_WORK_ROOT:-$PS3_TOOLCHAIN_ROOT/build/runtime-lv2/librt}/prx-${abi_subdir:-ilp32}"
    mkdir -p "$prx_work"
    "$CC" -c $abi_flag -mcpu=cell -O2 \
        -Werror=implicit-function-declaration \
        -Werror=incompatible-pointer-types \
        -Werror=int-conversion \
        -I"$PS3DK/ppu/include" \
        -o "$prx_work/lv2-prx-thread.o" "$runtime_src/lv2-prx-thread.c"
    rm -f "$install_gcc/liblv2prx.a"
    "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" rcs \
        "$install_gcc/liblv2prx.a" "$prx_work/lv2-prx-thread.o"
    cp -f "$install_gcc/liblv2prx.a" "$install_ps3dk/liblv2prx.a"

    # The start object of -mprx-with-runtime: the same records plus
    # module_prologue / module_epilogue, which run the constructors and
    # destructors of the module's static objects.
    say "building lv2-prx-crt-cxx.o ($abi_label, start object with constructors)"
    "$CC" -c $abi_flag -mcpu=cell -DPRX_WITH_RUNTIME \
        -o "$prx_work/lv2-prx-records.o" "$runtime_src/lv2-prx.S"
    "$CC" -c $abi_flag -mcpu=cell -O2 -Wall -Wextra -Werror \
        -o "$prx_work/lv2-prx-runtime.o" "$runtime_src/lv2-prx-runtime.c"
    "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ld" -r \
        "$prx_work/lv2-prx-records.o" "$prx_work/lv2-prx-runtime.o" \
        -o "$install_gcc/lv2-prx-crt-cxx.o"
    cp -f "$install_gcc/lv2-prx-crt-cxx.o" "$install_ps3dk/lv2-prx-crt-cxx.o"

    # Build native librt (replaces PSL1GHT's librt.a).  Each wrapper
    # compiles cleanly under both ILP32 and LP64 because the syscall
    # interface is ABI-invariant and width-sensitive types use newlib
    # typedefs throughout.
    if [[ -d "$librt_src" ]]; then
        say "building librt.a ($abi_label)"
        librt_work_root="${LIBRT_WORK_ROOT:-$PS3_TOOLCHAIN_ROOT/build/runtime-lv2/librt}"
        if [[ -n "$abi_subdir" ]]; then
            librt_work="$librt_work_root/$abi_subdir"
        else
            librt_work="$librt_work_root/ilp32"
        fi
        rm -rf "$librt_work"
        mkdir -p "$librt_work"
        librt_objs=""
        for src in "$librt_src"/*.c; do
            [[ -f "$src" ]] || continue
            obj="$librt_work/$(basename "${src%.c}.o")"
            # pthread.c: std::call_once runs its callable inside pthread_once, and
            # a throw must unwind through it to reset the once control (the cleanup
            # attribute there runs only in code built with -fexceptions).
            eh_flag=""
            [[ "$(basename "$src")" == pthread.c ]] && eh_flag="-fexceptions"
            "$CC" -c $abi_flag -mcpu=cell -O2 $eh_flag \
                -Werror=implicit-function-declaration \
                -Werror=incompatible-pointer-types \
                -Werror=int-conversion \
                -Wno-pointer-to-int-cast \
                -I"$librt_src" -I"$PS3DK/ppu/include" -o "$obj" "$src"
            librt_objs="$librt_objs $obj"
        done
        if [[ -n "$librt_objs" ]]; then
            "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" rcs \
                "$install_gcc/librt.a" $librt_objs
            cp -f "$install_gcc/librt.a" "$install_ps3dk/librt.a"
            # librt.a (this ABI) replaced the vendored PSL1GHT copy at this
            # path — log it for the installed-copy map (t_cab4a49d).  Emitted
            # here, once per ABI and only now that the archive actually landed
            # (guarded by -n librt_objs), so a skipped build never claims a
            # replacement.  The two literal paths below match
            # scripts/installed-copy-map.tsv and docs/installed-copy-map.md.
            if [[ -n "$abi_subdir" ]]; then
                ps3tc_replacing "ppu/lib/lp64/librt.a" "runtime/lv2/librt"
            else
                ps3tc_replacing "ppu/lib/librt.a" "runtime/lv2/librt"
            fi
        fi
        say "installed librt.a ($abi_label, $(echo $librt_objs | wc -w) objects)"

        # librt/pthread.c implements the POSIX thread API over the Lv-2
        # primitives, so -lrt is all a program needs.  Autoconf packages,
        # though, hardcode -lpthread (that is the FIRST thing cairo's
        # PTHREAD_LIBS tries, and most other projects never try anything
        # else), and a missing library makes the probe fail with no hint
        # of why.  Install libpthread.a as a linker script that redirects
        # to librt so those packages detect threads with no per-recipe
        # help — the point of the shim is that third-party sources build
        # unpatched.  A plain file, never a symlink: zip extraction has
        # eaten a symlinked archive here before.
        printf '/* PS3 Custom Toolchain: POSIX threads live in librt. */\nINPUT(-lrt)\n' \
            > "$install_gcc/libpthread.a"
        cp -f "$install_gcc/libpthread.a" "$install_ps3dk/libpthread.a"
        say "installed libpthread.a ($abi_label, linker script -> -lrt)"
    fi

    say "installed $install_gcc/{lv2-sprx.o,lv2-crti.o,lv2-crt0.o,lv2.ld,lv2-prx-crt.o,lv2-prx.ld,lv2-prx.specs} ($abi_label GCC startfile)"
    say "installed $install_ps3dk/{lv2-sprx.o,lv2-crti.o,lv2-crt0.o,lv2.ld,lv2-prx-crt.o,lv2-prx.ld,lv2-prx.specs} ($abi_label PS3DK mirror)"
done

# PSL1GHT's tools/sprxlinker/ ships an old sprxlinker that doesn't grok the
# 64-byte .sys_proc_prx_param we now emit; make_self.exe rejects the
# resulting ELF with "elf does not have a prx parameter section."  Our
# forked sprxlinker at tools/sprx-linker/ does.  PSL1GHT's `make install`
# deposits its stale binary into $PS3DEV/bin and $PS3DK/bin; overwrite both
# with the fork, from (in order) the tree, a build of it here, or the copy
# build-psl1ght.sh kept from before PSL1GHT's install (a prefix whose host
# tools came from a release).  The fork is recognised by its usage line.
# Idempotent — re-running just refreshes the binaries.
is_sprxlinker_fork() { [[ -f "$1" ]] && grep -aqF -- '[--lp64] [elf path]' "$1"; }
sprxlinker_fork="$PS3_TOOLCHAIN_ROOT/tools/sprx-linker/sprxlinker"
if [[ ! -x "$sprxlinker_fork" ]]; then
    say "building the sprxlinker fork in tools/sprx-linker/"
    make -C "$PS3_TOOLCHAIN_ROOT/tools/sprx-linker" CC="$host_cc" sprxlinker >/dev/null 2>&1 \
        || say "  could not build it here (libelf missing?)"
fi
if [[ ! -x "$sprxlinker_fork" ]] && is_sprxlinker_fork "${PS3DK_SPRXLINKER_KEEP:-}"; then
    sprxlinker_fork="$PS3DK_SPRXLINKER_KEEP"
fi
if [[ -x "$sprxlinker_fork" ]]; then
    say "overriding PSL1GHT's sprxlinker with our fork ($sprxlinker_fork)"
    # -D creates parent dirs - $PS3DK/bin doesn't exist on a fresh tree
    # until something else installs into it, and our override may run first.
    install -D -m 755 "$sprxlinker_fork" "$PS3DEV/bin/sprxlinker"
    install -D -m 755 "$sprxlinker_fork" "$PS3DK/bin/sprxlinker"
elif is_sprxlinker_fork "$PS3DEV/bin/sprxlinker"; then
    say "the installed sprxlinker is already the fork"
else
    say "WARNING: \$PS3DEV/bin/sprxlinker is PSL1GHT's old one, and every SELF will fail"
    say "         at make_self.  Build tools/sprx-linker (needs libelf), run build-sdk.sh"
    say "         without --no-host-tools, or reinstall the release host tools."
fi

say "done"
