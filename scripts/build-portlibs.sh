#!/usr/bin/env bash
# PS3 Custom Toolchain — portlibs
#
# Drives per-library recipes under scripts/portlibs/*.sh. Each recipe is
# self-contained: it fetches its tarball, verifies checksum, applies patches
# from patches/portlibs/<libname>/, configures and builds for powerpc64-ps3-elf,
# installs into $PS3DEV/portlibs/ppu.
#
# Every recipe runs TWICE per library: once for the ILP32 default (the
# powerpc64-ps3-elf-gcc default data model) and once for LP64 (-mlp64, the
# PSL1GHT build mode's data model), the LP64 pass installing its archives
# under $PS3DEV/portlibs/ppu/lib/lp64.  The two data models are separate
# archives because a PSL1GHT-mode (LP64) program must not link an ILP32
# portlib archive ("ILP32 and LP64 objects cannot be linked together");
# psl1ght patch 0030 puts portlibs/ppu/lib/lp64 on the link path in that
# mode.  Headers stay shared: the config headers the recipes generate
# (zconf.h, pixman config.h, ftconfig.h, cairo config.h, libzip config.h)
# carry sizeof(long)/sizeof(void*) probes that differ between the models,
# so each pass regenerates them into its own prefix; the shared include
# tree keeps the last pass's copy, which is pointer-width-safe for both
# models (the probes feed integer-type selection, not pointer layout).
#
# Ordering is critical (libpng needs zlib, freetype needs libpng, etc.), so
# recipes are executed in filename order.
#
# Usage:
#   build-portlibs.sh                # build everything in order
#   build-portlibs.sh zlib libpng    # build specific recipes by name

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck disable=SC1091
source "$script_dir/env.sh"

say() { printf "[portlibs] %s\n" "$*"; }
warn() { printf "[portlibs] WARNING: %s\n" "$*" >&2; }
die() { printf "[portlibs] ERROR: %s\n" "$*" >&2; exit 1; }

RECIPES_DIR="$PS3_TOOLCHAIN_ROOT/scripts/portlibs"
# ---------------------------------------------------------------------------
# Shared tarball fetch for the recipes below.
# ---------------------------------------------------------------------------
# Every recipe used to carry its own copy of:
#
#     for url in "${URLS[@]}"; do wget --continue -O "$TARBALL" "$url" && break
#
# which treats ANY 200 as success.  A mirror that answers 200 with the wrong
# bytes therefore ends the loop, and the good mirrors behind it are never
# tried.  That is not hypothetical: zlib.net rotated 1.3.1 off its top-level
# path and served an 11,916-byte HTML page under the tarball's name, so the
# v0.12.54 release build took the page, failed its checksum, and died with two
# working mirrors - including the release-tagged one - untried directly below.
#
# So verification moves INSIDE the loop: a mirror only counts as having worked
# if what it returned matches the pin.  An already-present file is verified
# too, because trusting it on existence alone lets one poisoned cache entry
# survive every later run - and --continue would happily resume onto it, which
# is why that flag is gone.
#
# This lives here, in the driver, rather than being patched into six recipes:
# the identical bug was in all six, and one implementation cannot drift.
portlib_fetch() {
    local tarball="$1" expected="$2"; shift 2
    local url actual

    if [[ -f "$tarball" ]]; then
        if [[ "$(sha256sum "$tarball" | awk '{print $1}')" == "$expected" ]]; then
            return 0
        fi
        echo "[portlibs] cached $tarball does not match its pin; discarding it" >&2
        rm -f "$tarball"
    fi

    for url in "$@"; do
        echo "[portlibs] fetching $url"
        if ! wget --quiet --timeout=30 --tries=3 -O "$tarball" "$url"; then
            rm -f "$tarball"
            continue
        fi
        actual="$(sha256sum "$tarball" | awk '{print $1}')"
        if [[ "$actual" == "$expected" ]]; then
            return 0
        fi
        echo "[portlibs]   $url returned content not matching the pin (got $actual); next mirror" >&2
        rm -f "$tarball"
    done

    echo "[portlibs] no mirror returned $tarball matching $expected" >&2
    return 1
}

PORTLIBS_INSTALL="$PS3DEV/portlibs/ppu"
BUILD="$PS3_BUILD_ROOT/portlibs"

[[ -x "$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc" ]] \
    || die "PPU toolchain not installed. Run scripts/build-ppu-toolchain.sh first."

mkdir -p "$BUILD" "$PORTLIBS_INSTALL"

export PORTLIBS="$PORTLIBS_INSTALL"
export PATH="$PS3DEV/ppu/bin:$PORTLIBS_INSTALL/bin:$PATH"
export PKG_CONFIG_PATH="$PORTLIBS_INSTALL/lib/pkgconfig:${PKG_CONFIG_PATH:-}"

# Cross-compile defaults consumed by all recipes.
export HOST_TRIPLE="powerpc64-ps3-elf"
export CC="$HOST_TRIPLE-gcc"
export CXX="$HOST_TRIPLE-g++"
export AR="$HOST_TRIPLE-ar"
export RANLIB="$HOST_TRIPLE-ranlib"
export STRIP="$HOST_TRIPLE-strip"
# No -fPIC: every portlib is a static archive linked into a fixed-address
# SELF, so PIC buys nothing — and under ILP32 -fPIC makes GCC 12.4 ICE on
# __thread variables (dynamic-TLS DTPREL unspec in DImode over SImode regs,
# seen in pixman-implementation.c).  Dropping it lets pixman's detected
# `TLS __thread` path compile.  If a portlib ever genuinely needs PIC,
# scope the flag to that recipe, not here.
export CFLAGS="-O2 -mcpu=cell"
# The SDK's own headers (ppu/include under $PS3DK) are NOT on the compiler's
# default search path — only newlib's are.  CMake ports get them from the
# toolchain file; autoconf ports need them here or they compile against
# newlib alone (concretely: <pthread.h> would be newlib's empty-body header
# instead of the SDK shadow that fronts the librt pthread shim).
export CPPFLAGS="-isystem $PS3DK/ppu/include${CPPFLAGS:+ $CPPFLAGS}"
export CXXFLAGS="$CFLAGS"

# The LP64 pass: same recipes, same source, one extra -mlp64 on every
# compile line, archives installed under $PORTLIBS_INSTALL/lib/lp64 instead
# of $PORTLIBS_INSTALL/lib.  -mlp64 (not -mpsl1ght) so the driver's
# powerpc64-ps3-elf-* tool names stay in use; the PSL1GHT-name aliases
# (ppu-gcc) imply the same data model, so either selects LP64 — the flag is
# what the recipes actually need to see.  Each pass builds in its own
# $PS3_BUILD_ROOT/portlibs/<abi> directory: an autotools tree configured
# for one data model cannot be reused for the other (the config headers it
# generates carry sizeof(long)/sizeof(void*) probes that differ), and
# make does not track the flag change.
LP64_CFLAGS="-O2 -mcpu=cell -mlp64"

# The LP64 archives must land FLAT in $PORTLIBS_INSTALL/lib/lp64/*.a, not in
# lib/lp64/lib/*.a.  That is the layout psl1ght patch 0030 (PR #436) puts on
# the link path (-L$(PORTLIBS)/lib/lp64) and the layout GCC's own multilib
# convention uses (-L <gcc-priv>/lp64 for the default LP64 model).  But every
# recipe installs with --prefix="$PORTLIBS" / CMAKE_INSTALL_PREFIX="$PORTLIBS",
# and both append /lib — so a recipe given PORTLIBS=<prefix> always writes to
# <prefix>/lib, never to a directory it is handed directly.  There is no value
# of PORTLIBS that makes --prefix produce .../lib/lp64.  So the LP64 pass
# stages under $PORTLIBS_INSTALL/lib/lp64 (giving lib/lp64/lib/*.a), and
# relocate_lp64() moves the archives up one level afterwards.  Headers are
# shared and ABI-neutral (see the note in relocate_lp64), so the LP64 pass
# overwrites them in place; no per-ABI include tree is needed.
relocate_lp64() {
    local stage="$PORTLIBS_INSTALL/lib/lp64"
    [[ -d "$stage/lib" ]] || return 0
    mkdir -p "$stage"
    # Move every installed file/dir up from lib/lp64/lib/* to lib/lp64/*.
    # Archives and pkg-config files land flat; bin/ (if any) too.
    find "$stage/lib" -mindepth 1 -maxdepth 1 -exec mv -t "$stage" {} +
    rmdir "$stage/lib" 2>/dev/null || true
    # The .pc files were generated with prefix=$stage, so libdir resolves to
    # ${exec_prefix}/lib = $stage/lib — which no longer exists after the move.
    # Rewrite libdir so it points at the flat archive directory (= $stage),
    # not at the nonexistent $stage/lib.  The generated files spell it three
    # ways: ${exec_prefix}/lib, ${prefix}/lib, or an absolute path; normalise
    # all of them to ${prefix}.
    if [[ -d "$stage/pkgconfig" ]]; then
        for pc in "$stage"/pkgconfig/*.pc; do
            [[ -f "$pc" ]] || continue
            sed -i "s|^libdir=.*|libdir=\${prefix}|" "$pc"
        done
    fi
}

# Stage the per-ABI environment.  Called before each pass with the ABI name
# ("ilp32" | "lp64"); exports PORTLIBS (the install prefix for this pass),
# the data-model CFLAGS/CXXFLAGS, and PORTLIB_ABI for recipes that need to
# know which pass they are in.
stage_abi() {
    local abi="$1"
    export PORTLIB_ABI="$abi"
    if [[ "$abi" == "lp64" ]]; then
        export PORTLIBS="$PORTLIBS_INSTALL/lib/lp64"
        export CFLAGS="$LP64_CFLAGS"
        export CXXFLAGS="$LP64_CFLAGS"
    else
        export PORTLIBS="$PORTLIBS_INSTALL"
        export CFLAGS="-O2 -mcpu=cell"
        export CXXFLAGS="$CFLAGS"
    fi
    export PKG_CONFIG_PATH="$PORTLIBS/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
    # Wipe the LP64 install tree before the pass: a stale tree from a previous
    # run (e.g. one left by an older layout) would make relocate_lp64's mv fail
    # with "Directory not empty" and, under set -e, abort the build.
    [[ "$abi" == "lp64" ]] && rm -rf "$PORTLIBS"
    mkdir -p "$PORTLIBS/lib" "$PORTLIBS/include"
}

discover_recipes() {
    # Recipes are *.sh files in scripts/portlibs/, executed in filename order.
    # User may pass specific names (without .sh) to filter.
    if [[ $# -eq 0 ]]; then
        find "$RECIPES_DIR" -maxdepth 1 -type f -name '*.sh' | sort
    else
        for name in "$@"; do
            local file="$RECIPES_DIR/$name.sh"
            # Opt-in recipes (scripts/portlibs/optional/, e.g. GPL libraries)
            # never run in the default build, only when named here.
            [[ -f "$file" ]] || file="$RECIPES_DIR/optional/$name.sh"
            [[ -f "$file" ]] || die "No recipe: $name (looked in $RECIPES_DIR and $RECIPES_DIR/optional)"
            echo "$file"
        done
    fi
}

run_recipe() {
    local recipe="$1"
    say "=== $(basename "$recipe") [$PORTLIB_ABI] ==="
    (
        cd "$BUILD/$PORTLIB_ABI"
        # shellcheck disable=SC1090
        source "$recipe"
    )
}

# The ports' configure tests and example programs link a PPU executable, which
# needs the libc and lv2 stub archives that build-cell-stub-archives.sh
# installs.  Without them every recipe fails late with "cannot find -lc_stub",
# so check before the first recipe runs.
for stub in libc_stub.a liblv2_stub.a; do
    [[ -e "$PS3DK/ppu/lib/$stub" ]] \
        || die "$PS3DK/ppu/lib/$stub is missing. Run scripts/build-sdk.sh --headers-only and scripts/build-cell-stub-archives.sh before scripts/build-portlibs.sh."
done

# An LP64 executable links liblv2 from ppu/lib/lp64, which only the SDK's own
# liblv2 provides (PSL1GHT builds liblv2 for ILP32 alone), and build-sdk.sh
# runs after this script.  Without it the LP64 link picks up the ILP32
# liblv2, so every LP64 configure link test fails (cairo then stops at
# "pthread requested but not found").  Install sdk/liblv2 first when the
# LP64 archive is missing; it builds both data models, and build-sdk.sh
# installs the same archives again later.
if [[ ! -e "$PS3DK/ppu/lib/lp64/liblv2.a" ]]; then
    say "installing sdk/liblv2 (the LP64 liblv2 the LP64 pass links)"
    make -C "$PS3_TOOLCHAIN_ROOT/sdk/liblv2" install
fi

mapfile -t RECIPES < <(discover_recipes "$@")
if [[ ${#RECIPES[@]} -eq 0 ]]; then
    # Fatal, not a warning: die() inside $(discover_recipes ...) runs in a
    # subshell, so a misspelt recipe name used to print an error and exit 0.
    die "No recipes found in $RECIPES_DIR (misspelt name?)"
fi

for abi in ilp32 lp64; do
    stage_abi "$abi"
    mkdir -p "$BUILD/$abi"
    for r in "${RECIPES[@]}"; do
        run_recipe "$r"
    done
done
relocate_lp64

say "=== Done ==="
say "portlibs installed at: $PORTLIBS_INSTALL (ILP32) and $PORTLIBS_INSTALL/lib/lp64 (LP64, flat)"
