#!/usr/bin/env bash
# portlibs recipe: tiny3d + libfont3d (wargio/tiny3d @ 9b02ae6, 2021-11-13)
#
# Sourced by scripts/build-portlibs.sh with a staged environment:
#   CC, CXX, AR, RANLIB, STRIP, CFLAGS, CXXFLAGS, PORTLIBS, HOST_TRIPLE,
#   plus PS3_TOOLCHAIN_ROOT / PS3DEV / PS3DK / PSL1GHT (scripts/env.sh).
# Current working directory is $PS3_BUILD_ROOT/portlibs.
#
# tiny3d is Hermes' small 3D/2D library over librsx; libfont3d draws bitmap
# and FreeType fonts with it.  A lot of PSL1GHT homebrew (AcidSampleV2 among
# them) links -ltiny3d -lfont3d.  Licence: the project README states it uses
# the PSL1GHT licence (MIT).
#
# Build system: its own PSL1GHT-style Makefiles (ppu_rules), run with the
# SDK's make; `make install` copies headers to $PORTLIBS/include and the
# archive to $PORTLIBS/lib.  The vertex shader ships pre-assembled
# (lib/source/vshader_text_normal.vcg.S), so no Cg compiler is involved.
# Depends on: the SDK runtime only (librsx, libgcm_sys); libfont3d's FreeType
# path needs freetype (030) at the application's link, not here.

set -euo pipefail

PKG=tiny3d
COMMIT=9b02ae6e9f21ff15185f8a3846bdca5304d7e0ae
TARBALL="$PKG-$COMMIT.tar.gz"
URLS=(
    "https://github.com/wargio/tiny3d/archive/$COMMIT.tar.gz"
)
SHA256="8f3005911ca974c00780bf431084100f064cf35236f7662bf52c61764ab36065"
SRC="$PKG-$COMMIT"

portlib_fetch "$TARBALL" "$SHA256" "${URLS[@]}" || exit 1

# GitHub names the top directory after the repository as it is spelt there
# ("tiny3D-<commit>"), so extract into our own directory instead of guessing.
rm -rf "$SRC"
mkdir -p "$SRC"
tar xf "$TARBALL" -C "$SRC" --strip-components=1

# Port patches (patches/portlibs/tiny3d/*.patch, -p1), as for libzip: a hunk
# that does not apply is fatal.
PATCHES="$PS3_TOOLCHAIN_ROOT/patches/portlibs/$PKG"
if [[ -d "$PATCHES" ]]; then
    for p in "$PATCHES"/*.patch; do
        [[ -f "$p" ]] || continue
        echo "[$PKG] applying $(basename "$p")"
        (cd "$SRC" && patch -p1 --forward --fuzz=0 --silent) < "$p" \
            || { echo "[$PKG] patch $(basename "$p") did not apply cleanly" >&2; exit 1; }
    done
fi

# Its Makefiles read PS3DEV / PSL1GHT / PORTLIBS the PSL1GHT way and call
# the ppu-* tools; nothing else from the driver's CC/CFLAGS applies.  Two
# things the driver must force per pass, because PSL1GHT's ppu_rules
# hardcodes them and a recipe's environment export cannot override a
# makefile's own := assignment:
#   - PORTLIBS: ppu_rules line 11 sets it to $(PS3DEV)/portlibs/ppu, so
#     the LP64 pass would install into the ILP32 slot.  Passed on the make
#     command line, which beats the makefile assignment.
#   - the data model: base_rules hardcodes CC := ppu-gcc, whose default on
#     the -mpsl1ght branch is LP64.  MACHDEP (appended to CFLAGS by the
#     Makefiles) carries -mno-psl1ght for the ILP32 pass; the LP64 pass
#     needs nothing (ppu-gcc is already LP64).  PS3DK_PPU_MULTIDIR= keeps
#     psl1ght patch 0030 from adding the LP64 -L directories to the ILP32
#     pass's link line (it detects the compiler's default multilib, which
#     is lp64 for ppu-gcc regardless of the -mno-psl1ght in MACHDEP).
export PORTLIBS
mkdir -p "$PORTLIBS/include" "$PORTLIBS/lib"
TINY3D_MACHDEP=""
TINY3D_MULTIDIR=""
if [[ "${PORTLIB_ABI:-ilp32}" == "ilp32" ]]; then
    TINY3D_MACHDEP="-mno-psl1ght"
    TINY3D_MULTIDIR="PS3DK_PPU_MULTIDIR="
fi
make -C "$SRC/lib" install PORTLIBS="$PORTLIBS" MACHDEP="$TINY3D_MACHDEP" $TINY3D_MULTIDIR
make -C "$SRC/libfont" install PORTLIBS="$PORTLIBS" MACHDEP="$TINY3D_MACHDEP" $TINY3D_MULTIDIR

for f in "$PORTLIBS/lib/libtiny3d.a" "$PORTLIBS/lib/libfont3d.a" \
         "$PORTLIBS/include/tiny3d.h" "$PORTLIBS/include/libfont.h"; do
    [[ -s "$f" ]] || { echo "[portlibs] tiny3d: missing $f after install" >&2; exit 1; }
done
