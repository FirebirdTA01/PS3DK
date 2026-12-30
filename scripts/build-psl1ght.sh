#!/usr/bin/env bash
# PS3 Custom Toolchain — PSL1GHT runtime
#
# Builds the PSL1GHT runtime (PPU + SPU libraries, tools, samples) against our
# new toolchain. Applies the v3 RFC patch series from patches/psl1ght/ to:
#   - Migrate symbol/type/constant naming to the platform ABI style (cellXxx, CellXxx,
#     CELL_XXX_*).
#   - Ship psl1ght-compat.h aliasing legacy names for 1-2 releases.
#   - Add the NV40-FP fragment shader assembler.
#   - Complete networking (getaddrinfo, select/poll).
#
# Installs into $PS3DEV/psl1ght (also used as $PSL1GHT by sample Makefiles).

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck disable=SC1091
source "$script_dir/env.sh"
# The compiler adds the SDK include directory by default (gcc-16.x patch 0068); building the
# toolchain, the runtime or the SDK itself must never see an installed SDK's headers.
export PS3DK_NO_DEFAULT_INCLUDE=1

say() { printf "[psl1ght] %s\n" "$*"; }
warn() { printf "[psl1ght] WARNING: %s\n" "$*" >&2; }
die() { printf "[psl1ght] ERROR: %s\n" "$*" >&2; exit 1; }

SRC="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT"
PATCHES="$PS3_TOOLCHAIN_ROOT/patches/psl1ght"
# PSL1GHT runtime now installs into $PS3DK so libsysbase / libc / librt /
# liblv2 land at $PS3DK/ppu/lib — the path the PPU GCC driver reads from
# the PS3DK env var via getenv() in its LIB_LV2_SPEC.  Same for SPU libs
# and the ppu_rules / spu_rules / base_rules Makefile fragments used by
# sample builds.  Older builds installed under $PS3DEV/psl1ght; the
# previous tree can be deleted by hand once a fresh PS3DK install is
# verified.
INSTALL="$PS3DK"

# Verify toolchains are built.
[[ -x "$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc" ]] \
    || die "PPU toolchain not installed. Run scripts/build-ppu-toolchain.sh first."
[[ -x "$PS3DEV/spu/bin/spu-elf-gcc" ]] \
    || die "SPU toolchain not installed. Run scripts/build-spu-toolchain.sh first."

# Verify PSL1GHT source is present (cloned by bootstrap.sh).
[[ -d "$SRC" ]] \
    || die "PSL1GHT source not at $SRC. Run scripts/bootstrap.sh first."

cd "$SRC"

# Apply the patch series to a CLEAN tree, so the result depends only on the
# series and not on what a previous run left behind: a regenerated patch does
# not apply over its old version, and the old "--forward + warn" path then
# carried on building with stale headers (release CI run 33282807246).  A hunk
# that fails on a clean tree means the tree is not what the series expects
# (upstream moved, or the series is stale), so that is fatal now.
if [[ -d "$SRC/.git" ]]; then
    say "resetting PSL1GHT source tree before applying the patch series"
    # -x as well: the generated SPU-image wrappers (common/libspumars/ppu/ppu/,
    # *_module.c) and their objects are gitignored, so a plain clean leaves the
    # previous run's objects behind; make then reuses them as-is and the data
    # model of whatever built them last leaks into this build.
    git -C "$SRC" checkout -q -- . && git -C "$SRC" clean -fdxq
fi
if [[ -d "$PATCHES" ]]; then
    if [[ -f "$PATCHES/series" ]]; then
        patch_list=( $(grep -v '^#' "$PATCHES/series" | grep -v '^\s*$') )
    else
        patch_list=( $(cd "$PATCHES" && ls *.patch 2>/dev/null | sort) )
    fi
    for p in "${patch_list[@]}"; do
        say "Applying $p"
        patch -p1 --forward --fuzz=0 --silent < "$PATCHES/$p" \
            || die "Patch $p did not apply cleanly: $SRC is not the tree the series expects"
    done
else
    say "No psl1ght patches (patches/psl1ght/ absent — building vanilla)"
fi

# PSL1GHT's Makefile expects PSL1GHT to point at the install root.
export PSL1GHT="$INSTALL"

say "install-ctrl (copies ppu_rules / spu_rules / base_rules to \$PSL1GHT)"
make install-ctrl

# PSL1GHT's ppu_rules call the PSL1GHT tool names through PATH (PREFIX := ppu-),
# and the PPU driver builds those names in the PSL1GHT mode (-mpsl1ght: LP64,
# gcc-16.x patch 0094) for PSL1GHT applications.  PSL1GHT's own libraries here
# are the ILP32 build that ppu/lib holds, so for this make the ppu-gcc / ppu-g++
# / ppu-c++ / ppu-cpp it finds first are scripts that run the cross-compiler
# names (powerpc64-ps3-elf-*), which keep the ILP32 default.  ppu_rules,
# spu_rules and data_rules each prepend $(PS3DEV)/ppu/bin (or spu/bin) to an
# exported PATH, so the shim goes in as a make command-line PATH: that beats
# the Makefiles' assignments and reaches every sub-make.  It lists the tool
# directories the rules would have added, behind the shim.
ilp32_shim="$(mktemp -d)"
for t in gcc g++ c++ cpp; do
    printf '#!/usr/bin/env bash\nexec "%s/ppu/bin/powerpc64-ps3-elf-%s" "$@"\n' "$PS3DEV" "$t" > "$ilp32_shim/ppu-$t"
    chmod +x "$ilp32_shim/ppu-$t"
done
say "make (builds ppu + spu + common + tools; PPU through the ILP32 shim $ilp32_shim)"
shim_path="$ilp32_shim:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin:$PATH"
make -j"$(nproc 2>/dev/null || echo 4)" PATH="$shim_path"

# PSL1GHT's install below replaces $PS3DEV/bin/sprxlinker with its own old
# one, which every SELF then fails at make_self ("elf does not have a prx
# parameter section.").  build-runtime-lv2.sh puts the PS3DK fork back from
# the tree when it can; for a prefix whose host tools came from a release
# (build-sdk.sh --no-host-tools afterwards), keep the installed fork so it
# can be restored.  The fork is recognised by its usage line ("[--lp64]").
# The kept copy is replaced only by a fork: after a run that got through
# PSL1GHT's install and then failed before build-runtime-lv2.sh restored the
# fork, the installed tool is PSL1GHT's, and the copy from the earlier run is
# the only good one left.  The copy goes to a temporary name and is checked
# there, so an interrupted copy never takes the kept copy's place.
sprxlinker_keep="$PS3_BUILD_ROOT/psl1ght-tools/sprxlinker.ps3dk"
if [[ -f "$PS3DEV/bin/sprxlinker" ]]; then
    mkdir -p "$(dirname "$sprxlinker_keep")"
    cp -p "$PS3DEV/bin/sprxlinker" "$sprxlinker_keep.new"
    if grep -aqF -- '[--lp64] [elf path]' "$sprxlinker_keep.new"; then
        mv -f "$sprxlinker_keep.new" "$sprxlinker_keep"
        say "kept the installed PS3DK sprxlinker across PSL1GHT's install"
    else
        rm -f "$sprxlinker_keep.new"
        if [[ -f "$sprxlinker_keep" ]]; then
            say "the installed sprxlinker is PSL1GHT's; keeping the copy from an earlier run"
        fi
    fi
fi
export PS3DK_SPRXLINKER_KEEP="$sprxlinker_keep"

say "install PSL1GHT without overwriting SDK-owned PPU headers"
# The install makes rebuild anything they find out of date (an SPU image a PPU
# object embeds, for example), so they get the ILP32 shim too: without it such
# a rebuild would compile LP64 objects into the ILP32 ppu/lib.
PSL1GHT_MAKE_PATH="$shim_path" bash "$script_dir/install-psl1ght.sh" "$SRC"
rm -f "$ilp32_shim"/ppu-* && rmdir "$ilp32_shim"

# --------------------------------------------------------------------
# make_sprx — native host build
# --------------------------------------------------------------------
# PSL1GHT's tools/ Makefile installs make_self / make_self_npdrm /
# fself / package_finalize into $PS3DEV/bin, but the SPRX flavour of
# make_self exists nowhere upstream: without this step only the Windows
# cross-build (build-host-tools-windows.sh) produces make_sprx, and a
# native prefix fails ps3_add_prx(... SIGN) at the ps3-self.cmake tool
# probe.  The relabelled source comes from scripts/gen-make-sprx-source.sh
# (the single home of the sed + drift guards); link flags mirror the
# geohot tools' own: gmp + libcrypto (openssl) + libz.
say "make_sprx (native build of the SPRX-flavoured make_self)"
_sprx_gen="$PS3_BUILD_ROOT/psl1ght-tools/make_self_sprx.c"
"$script_dir/gen-make-sprx-source.sh" "$SRC/tools/geohot/make_self.c" "$_sprx_gen"
mkdir -p "$PS3DEV/bin"
# -I tools/geohot because the generated copy lives outside the source
# dir and make_self.c's own includes are relative to it.
# Compiler mirrors the geohot siblings' Makefile rule (CC := $(PREFIX)gcc)
# so make_sprx and make_self always move together under CC/PREFIX —
# they are the same program and the acceptance treats them as peers.
# CC can legitimately carry a launcher prefix - all three release jobs set
# CC="ccache gcc" - so it is a command LINE, not a command name.  Quoting it as
# a single word made the shell look for a program literally called "ccache gcc"
# and exit 127, which is what broke the v0.12.46 Windows toolchain job.  Leaving
# it unquoted would split correctly but would also glob, so split it explicitly.
IFS=' ' read -r -a _cc_cmd <<< "${CC:-${PREFIX:-}gcc}"
# -I"$script_dir" so the generated copies' #include "ps3dk-host-input-check.h"
# resolves; -I"$SRC/tools/geohot" because the generated copies live outside the
# source dir and make_self.c's own includes are relative to it.
"${_cc_cmd[@]}" -O2 -I"$SRC/tools/geohot" -I"$script_dir" -DSPRX "$_sprx_gen" \
    -lgmp -lcrypto -lz -o "$PS3DEV/bin/make_sprx"
# make_self / make_self_npdrm: PSL1GHT's tools/ Makefile installed them from the
# unmodified make_self.c above; replace both with builds of the copy that carries
# the certified-file header data-length fix (scripts/gen-make-self-source.sh), so all three
# signers write the stored data size.
say "make_self, make_self_npdrm (rebuilt with the certified-file header data-length fix)"
_self_gen="$PS3_BUILD_ROOT/psl1ght-tools/make_self_fixed.c"
"$script_dir/gen-make-self-source.sh" "$SRC/tools/geohot/make_self.c" "$_self_gen"
"${_cc_cmd[@]}" -O2 -I"$SRC/tools/geohot" -I"$script_dir" "$_self_gen" \
    -lgmp -lcrypto -lz -o "$PS3DEV/bin/make_self"
"${_cc_cmd[@]}" -O2 -I"$SRC/tools/geohot" -I"$script_dir" -DNPDRM "$_self_gen" \
    -lgmp -lcrypto -lz -o "$PS3DEV/bin/make_self_npdrm"
# package_finalize and fself: PSL1GHT's tools/ Makefile installed them unmodified
# above; replace both with builds of the corrected copies that refuse a missing,
# empty, short or unreadable input with one message and exit 1, and leave no
# output file behind (scripts/gen-package-finalize-source.sh, gen-fself-source.sh).
say "package_finalize, fself (rebuilt with the bad-input refusal)"
_pf_gen="$PS3_BUILD_ROOT/psl1ght-tools/package_finalize_fixed.c"
"$script_dir/gen-package-finalize-source.sh" "$SRC/tools/geohot/package_finalize.c" "$_pf_gen"
"${_cc_cmd[@]}" -O2 -I"$SRC/tools/geohot" -I"$script_dir" "$_pf_gen" \
    -lcrypto -lz -o "$PS3DEV/bin/package_finalize"
_fs_gen="$PS3_BUILD_ROOT/psl1ght-tools/fself_main.c"
"$script_dir/gen-fself-source.sh" "$SRC/tools/fself/source/main.c" "$_fs_gen"
"${_cc_cmd[@]}" -O2 -I"$SRC/tools/fself/include" -I"$script_dir" "$_fs_gen" \
    "$SRC/tools/fself/source/self.c" "$SRC/tools/fself/source/tools.c" \
    "$SRC/tools/fself/source/sha1.c" -lz -o "$PS3DEV/bin/fself"
unset _sprx_gen _self_gen _pf_gen _fs_gen _cc_cmd
say "installed $PS3DEV/bin/make_sprx"

# --------------------------------------------------------------------
# CRT override — PSL1GHT-stale-runtime regression guard
# --------------------------------------------------------------------
# PSL1GHT's `make install` writes its own lv2-sprx.o / lv2-crti.o /
# lv2-crt0.o / lv2.ld into $PS3DEV/ppu/powerpc64-ps3-elf/lib/ — the
# directory GCC searches via the "%s" suffix in STARTFILE_LV2_SPEC.
# Those files predate our compact-OPD migration and our cellos-lv2 ABI
# spec work:
#
#   * lv2-sprx.o has a 40-byte .sys_proc_prx_param (PSL1GHT-era);
#     the modern Lv-2 loader (and RPCS3) require the 64-byte form per
#     docs/abi/cellos-lv2-abi-spec.md section 3.  Symptom: PSL1GHT's
#     own make_self refuses with "elf does not have a prx parameter
#     section.", or the SELF builds and RPCS3 segfaults during load
#     ("Segfault reading 0x0 at <host_addr>" with PC stuck at the
#     ELF's ._start) because the loader can't parse the 40-byte
#     descriptor and bails before transferring control.
#
#   * lv2-crti.o emits ELFv1 24-byte .opd entries with section flags
#     "ax".  Mixed with our compact 8-byte .opd from C / C++ TUs, the
#     binutils edit_opd path produces a Frankenstein .opd whose first
#     few entries have entry_ea_32 = 0 (the high zero-bytes of the
#     64-bit entry_ea), so anything walking those entries via
#     bl-redirect or __init_array crashes.
#
#   * lv2-crt0.o reads TOC from offset +8 of the __start descriptor
#     (assumes 24-byte ELFv1 layout).  In compact-OPD output the TOC
#     field is at offset +4 (32-bit, lwz-loaded into r2).
#
# The fix is run-it-after-PSL1GHT, encoded here so a fresh
# build-psl1ght.sh leaves a working tree.  scripts/build-runtime-lv2.sh
# rebuilds runtime/lv2/crt/{lv2-sprx,lv2-crti,crt0}.S into compact-OPD
# objects (along with the 64-byte .sys_proc_prx_param payload) and
# overwrites PSL1GHT's stale copies at the GCC startfile path and the
# $PS3DK mirror, plus replaces $PS3DEV/bin/sprxlinker with our fork
# from tools/sprx-linker/.
#
# Skipping this step is the regression mode that surfaced in the
# Apr 25 WSL2/cross-build commit train — PSL1GHT got rebuilt, the
# CRT override step was missing from the orchestration, every C++
# sample crashed during SELF load, and the symptom looked like a
# compiler / .opd / .TOC. issue (it isn't — the .opd looked broken
# only because PSL1GHT's 24-byte lv2-crti.o was being merged with our
# compact entries).  See the commit message for build(toolchain):
# wire build-runtime-lv2.sh into build-psl1ght.sh for the full
# investigation log.
#
# The sprxlinker fork must exist before build-runtime-lv2.sh runs: it
# replaces PSL1GHT's stale sprxlinker (which only accepts the legacy 40-byte
# .sys_proc_prx_param and rejects our spec-correct 64-byte one with "elf does
# not have a prx parameter section.").  A fresh tree has no fork, so build it
# here rather than warning about it afterwards.
if [[ ! -x "$PS3_TOOLCHAIN_ROOT/tools/sprx-linker/sprxlinker" && -f "$PS3_TOOLCHAIN_ROOT/tools/sprx-linker/Makefile" ]]; then
    say "building tools/sprx-linker (the sprxlinker fork)"
    make -C "$PS3_TOOLCHAIN_ROOT/tools/sprx-linker"
fi
say "running build-runtime-lv2.sh to override PSL1GHT's CRT with our compact-OPD runtime"
"$script_dir/build-runtime-lv2.sh"

say "=== Done ==="
say "PSL1GHT installed at: $INSTALL"
say "Try: cd samples/hello-ppu-c++17 && make"
