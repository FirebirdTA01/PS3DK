#!/usr/bin/env bash
# Install PSL1GHT without replacing SDK-owned pointer-width-safe PPU headers.
set -euo pipefail
if [[ $# -ne 1 ]]; then
    printf 'Usage: %s PSL1GHT_SOURCE\n' "$0" >&2
    exit 2
fi
src=$1
: "${PSL1GHT:?PSL1GHT must name the install root}"

# Exact paths only: every other sys/ and lv2/ header remains upstream-owned.
owned=(sys/mutex.h sys/cond.h sys/event_queue.h sys/sem.h sys/systime.h sys/spu.h
       sys/thread.h sys/process.h sys/synchronization.h sys/file.h sys/lv2_fs_ext.h
       ppu-asm.h sys/prx.h lv2/prx.h sys/tty.h sys/interrupt.h)
excludes=()
for header in "${owned[@]}"; do excludes+=("--exclude=./$header"); done
mkdir -p "$PSL1GHT/ppu/include"
tar -C "$src/ppu/include" "${excludes[@]}" -cf - . |
    tar -C "$PSL1GHT/ppu/include" -xf -

# Preserve upstream CRT, archive, SPU, common-header and host-tool dispatch.
# PSL1GHT_MAKE_PATH (set by build-psl1ght.sh): the PATH for these makes, given
# on the make command line so it beats the PATH the PSL1GHT rules export; it
# puts the ILP32 ppu-* shim first, so anything rebuilt here stays ILP32.
make_path=()
[ -n "${PSL1GHT_MAKE_PATH:-}" ] && make_path=("PATH=$PSL1GHT_MAKE_PATH")
make -C "$src/ppu" -o install-headers install ${make_path[@]+"${make_path[@]}"}
for component in spu common tools; do
    make -C "$src/$component" install ${make_path[@]+"${make_path[@]}"}
done

# The spumars PPU archives (libspumars, libspumarsjq, libspumarstask) are
# built by ppu-gcc, whose default data model on the -mpsl1ght branch is LP64,
# and the PSL1GHT Makefile installs them to $(PSL1GHT)/ppu/lib.  They must
# also be present in $(PSL1GHT)/ppu/lib/lp64 so that an LP64 program (the
# PSL1GHT build mode) links against them instead of falling through to an
# ILP32 archive in $(PSL1GHT)/ppu/lib — the same multilib contract the SDK's
# stub archives follow (ppu/lib + ppu/lib/lp64).  Copy, don't move: the
# ppu/lib copies stay for ILP32 consumers.
if [[ -d "$PSL1GHT/ppu/lib" ]]; then
    mkdir -p "$PSL1GHT/ppu/lib/lp64"
    for lib in libspumars.a libspumarsjq.a libspumarstask.a; do
        [[ -f "$PSL1GHT/ppu/lib/$lib" ]] && cp -f "$PSL1GHT/ppu/lib/$lib" "$PSL1GHT/ppu/lib/lp64/$lib"
    done
fi
