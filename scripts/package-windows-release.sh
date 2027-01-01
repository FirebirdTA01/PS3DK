#!/usr/bin/env bash
# PS3 Custom Toolchain — Windows release packager
#
# Combines the cross-built Windows-hosted toolchain ($PS3DEV.win/) with the
# host-agnostic SDK runtime artifacts from $PS3DEV/ (PSL1GHT, portlibs,
# ps3dk) and pre-built Windows host tools (Rust CLIs + rsx-cg-compiler +
# sprx-linker) into a single zip:
#
#   ps3-sdk-vX.Y.Z-windows-x86_64.zip
#
# End users extract the zip, run setup.cmd to set %PS3DEV% and prepend
# bin/ on PATH, and the toolchain is usable on Windows.
#
# Prerequisites:
#   1. Stage 0 (native Linux) PPU+SPU+PSL1GHT+portlibs+SDK built into
#      $PS3DEV.
#   2. Stage 1 (cross to mingw32) PPU+SPU built into $PS3DEV.win.  Drive
#      this via:
#        ./scripts/build-ppu-toolchain.sh --host=x86_64-w64-mingw32
#        ./scripts/build-spu-toolchain.sh --host=x86_64-w64-mingw32
#   3. Windows host tools zip (ps3-sdk-tools-vX.Y.Z-windows-x86_64.zip)
#      produced by .github/workflows/release.yml's build-host-tools-windows
#      job.  Pass via --tools-zip=PATH or place at the default location
#      (see TOOLS_ZIP below).
#
# Output: $OUTPUT_DIR/ps3-sdk-vX.Y.Z-windows-x86_64.zip + .sha256.

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck disable=SC1091
source "$script_dir/env.sh"

say()  { printf "[pkg-win] %s\n" "$*"; }
warn() { printf "[pkg-win] WARNING: %s\n" "$*" >&2; }
die()  { printf "[pkg-win] ERROR: %s\n" "$*" >&2; exit 1; }

# Defaults.
HOST_TRIPLE="x86_64-w64-mingw32"
WIN_PREFIX="${PS3DEV}.win"
OUTPUT_DIR="$PS3_TOOLCHAIN_ROOT/stage/release"
TOOLS_ZIP=""

for arg in "$@"; do
    case "$arg" in
        --host=*)        HOST_TRIPLE="${arg#--host=}" ;;
        --win-prefix=*)  WIN_PREFIX="${arg#--win-prefix=}" ;;
        --output-dir=*)  OUTPUT_DIR="${arg#--output-dir=}" ;;
        --tools-zip=*)   TOOLS_ZIP="${arg#--tools-zip=}" ;;
        --help|-h)
            cat <<EOF
Usage: $0 [options]

Options:
  --host=TRIPLE        Target host triple (default: x86_64-w64-mingw32)
  --win-prefix=PATH    Path to cross-built toolchain prefix (default: \$PS3DEV.win)
  --output-dir=PATH    Where to write the release zip (default: stage/release)
  --tools-zip=PATH     Path to ps3-sdk-tools-*-windows-x86_64.zip from CI
                       (the Windows host tools archive built by release.yml)
  -h, --help           Show this help.
EOF
            exit 0
            ;;
        *) warn "Unknown argument: $arg" ;;
    esac
done

# Sanity checks.
[[ -d "$PS3DEV" ]]      || die "Native install missing: $PS3DEV (run stage 0 first)"
[[ -d "$WIN_PREFIX" ]]  || die "Cross-built prefix missing: $WIN_PREFIX (run stage 1 first)"
[[ -x "$WIN_PREFIX/ppu/bin/powerpc64-ps3-elf-gcc.exe" ]] \
    || die "$WIN_PREFIX/ppu/bin/powerpc64-ps3-elf-gcc.exe not found — run build-ppu-toolchain.sh --host=$HOST_TRIPLE"
[[ -x "$WIN_PREFIX/spu/bin/spu-elf-gcc.exe" ]] \
    || die "$WIN_PREFIX/spu/bin/spu-elf-gcc.exe not found — run build-spu-toolchain.sh --host=$HOST_TRIPLE"
# The shipped PPU GDB: the Windows SDK carries a working
# powerpc64-ps3-elf-gdb.exe, built against the pinned static GMP/MPFR.
[[ -x "$WIN_PREFIX/ppu/bin/powerpc64-ps3-elf-gdb.exe" ]] \
    || die "$WIN_PREFIX/ppu/bin/powerpc64-ps3-elf-gdb.exe not found — build_gdb() must build the cross GDB (pinned GMP/MPFR)"
# The static link is the point of building GMP/MPFR from source: the .exe must
# carry no DLL runtime dependency beyond what every Windows install ships.
# "The .exe exists" cannot prove that; read its import table instead.  Any DLL
# name that is not a Windows system DLL (kernel32, msvcrt, user32, ...) means a
# support library leaked into the dependency list (libgmp-10.dll, libmpfr-6.dll,
# libstdc++-6.dll, libgcc_s_seh-1.dll, libwinpthread-1.dll must not appear).
#
# check_gdb_imports <dll-name>... : every name must be a Windows system DLL.
# mingw-w64 import libraries write the classic names in upper case (KERNEL32.dll),
# so each name is lower-cased before the comparison; the UCRT names
# (api-ms-win-crt-*.dll, ucrtbase.dll) are system DLLs too.  An empty list, or
# one without kernel32.dll, is a failure: an objdump that errored would print
# nothing and must not pass as "all good".
check_gdb_imports() {
    local -a names=("$@")
    if [[ ${#names[@]} -eq 0 ]]; then
        return 1
    fi
    local has_kernel32=0
    local dll
    for dll in "${names[@]}"; do
        dll="${dll,,}"
        case "$dll" in
            kernel32.dll) has_kernel32=1 ;;
            msvcrt.dll|user32.dll|advapi32.dll|shell32.dll|ws2_32.dll| \
            bcrypt.dll|ncrypt.dll|gdi32.dll|ole32.dll|version.dll|winmm.dll| \
            iphlpapi.dll|psapi.dll|setupapi.dll|dbghelp.dll|uxtheme.dll| \
            dwmapi.dll|shlwapi.dll|oleaut32.dll|wininet.dll|crypt32.dll|secur32.dll| \
            ucrtbase.dll|api-ms-win-crt-*.dll)
                ;;
            *) return 1 ;;
        esac
    done
    [[ $has_kernel32 -eq 1 ]]
}

# check_gdb_has_iconv <exe> : the shipped GDB .exe must carry a real iconv, not
# GDB's stand-in for it.  Without iconv, GDB cannot convert a symbol name from
# the host encoding (CP1252 on Windows) to UTF-32, so every name lookup
# (break main, info address) fails with "could not convert ... to UTF-32" and
# "set host-charset UTF-8" is refused.  The mingw-w64 cross-build has no
# packaged iconv, so build_gdb() builds GNU libiconv static for the host triple
# and points GDB at it with --with-libiconv-prefix; this check is the gate that
# that actually happened.  A GDB built with the stand-in has no libiconv symbol,
# so the check looks for the libiconv symbol table entries (libiconv_open /
# _libiconv_version) in the .exe; an objdump that errored prints nothing and
# must not pass.
check_gdb_has_iconv() {
    local exe="$1"
    [[ -s "$exe" ]] || return 1
    local symtool="${HOST_TRIPLE:-}-nm"
    command -v "$symtool" >/dev/null 2>&1 || symtool="nm"
    command -v "$symtool" >/dev/null 2>&1 || return 1
    local syms
    syms="$("$symtool" "$exe" 2>/dev/null | awk '{print $3}' | grep -ixE 'libiconv_open|_libiconv_version' | sort -u)"
    [[ -n "$syms" ]]
}

if ! command -v "${HOST_TRIPLE}-objdump" >/dev/null 2>&1 && \
   ! command -v objdump >/dev/null 2>&1; then
    die "no objdump for $HOST_TRIPLE on PATH; the release job must have the cross binutils installed to verify the GDB .exe import table"
fi
pe_objdump="${HOST_TRIPLE}-objdump"
command -v "$pe_objdump" >/dev/null 2>&1 || pe_objdump="objdump"
mapfile -t gdb_imports < <("$pe_objdump" -p "$WIN_PREFIX/ppu/bin/powerpc64-ps3-elf-gdb.exe" 2>/dev/null \
    | awk '/DLL Name:/{print $3}' | sort -u)
if ! check_gdb_imports "${gdb_imports[@]}"; then
    die "powerpc64-ps3-elf-gdb.exe imports a non-system DLL, or its import list is empty / lacks kernel32.dll — the static GMP/MPFR link is not static (check build_gdb()'s -static flags and the pinned prereqs); imports: ${gdb_imports[*]}"
fi
say "powerpc64-ps3-elf-gdb.exe imports only system DLLs: ${gdb_imports[*]}"

if ! check_gdb_has_iconv "$WIN_PREFIX/ppu/bin/powerpc64-ps3-elf-gdb.exe"; then
    die "powerpc64-ps3-elf-gdb.exe carries no iconv (no libiconv_open / _libiconv_version symbol): GDB fell back to its stand-in for iconv and cannot convert a symbol name from the host encoding, so every name lookup fails.  Check that build_gdb() builds GNU libiconv static for the host triple and passes --with-libiconv-prefix, and that the GDB build tree's config.cache is not stale (a cache from before libiconv existed keeps am_cv_func_iconv=no)"
fi
say "powerpc64-ps3-elf-gdb.exe carries a real iconv (libiconv symbols present)"

# Version: from version.sh (matches the rest of the release pipeline).
VERSION="$("$script_dir/version.sh" --format=plain)"
[[ -n "$VERSION" ]] || die "scripts/version.sh produced no version string"
say "Version: $VERSION"

# Staging directory is wiped each run for reproducibility.
STAGE_NAME="ps3-sdk-${VERSION}-windows-x86_64"
STAGE_DIR="$OUTPUT_DIR/$STAGE_NAME"
ZIP_PATH="$OUTPUT_DIR/${STAGE_NAME}.zip"
mkdir -p "$OUTPUT_DIR"

# Defensive guard: refuse to wipe a path that doesn't match our expected
# staging-name pattern.  Catches accidental misuse like
# --output-dir=/ or --output-dir=$HOME.
case "$STAGE_DIR" in
    */ps3-sdk-*-windows-x86_64) ;;
    *) die "Refusing to rm -rf '$STAGE_DIR' — does not match the expected ps3-sdk-*-windows-x86_64 pattern" ;;
esac
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR"

say "Staging into $STAGE_DIR"

# Layout philosophy: the resulting zip extracts to a single directory the
# user sets %PS3DK% to.  PS3DK is the umbrella — toolchain binaries live
# under PS3DK/ppu/bin and PS3DK/spu/bin, runtime libraries (libsysbase,
# librt, liblv2, ...) live under PS3DK/ppu/lib, and the PSL1GHT-style
# Makefile rule fragments (ppu_rules, spu_rules, base_rules, data_rules)
# sit at PS3DK/.  The PPU GCC driver reads %PS3DK% via getenv() in
# LIB_LV2_SPEC and -L resolves directly against PS3DK/ppu/lib.

# 1. Cross-built toolchain (PPU + SPU host binaries + per-arch lib trees).
say "Copying PPU toolchain from $WIN_PREFIX/ppu"
cp -a "$WIN_PREFIX/ppu" "$STAGE_DIR/ppu"
say "Copying SPU toolchain from $WIN_PREFIX/spu"
cp -a "$WIN_PREFIX/spu" "$STAGE_DIR/spu"

# 1b. Refresh target sysroots from the native install.  The cross-build's
# target-lib snapshot was taken at cross-build time; PSL1GHT / SDK installs
# that landed afterwards (lv2-crt*.o, lv2.ld, additional .a's) live only
# in the native tree.  Overlay them onto the Windows package so the
# resulting toolchain sees the latest target-side artefacts.  Target libs
# are PowerPC / SPU ELF — host-agnostic.  Its bin/ is not: binutils
# installs the native (Linux) as/ld/ar/... there, and copying it put a
# Linux ELF beside every Windows .exe of the same name.
for arch_pair in "ppu:powerpc64-ps3-elf" "spu:spu-elf"; do
    arch="${arch_pair%%:*}"
    target="${arch_pair##*:}"
    if [[ -d "$PS3DEV/$arch/$target" ]]; then
        say "Refreshing $arch/$target sysroot from native install"
        mkdir -p "$STAGE_DIR/$arch/$target"
        tar -C "$PS3DEV/$arch/$target" --exclude=./bin -cf - . \
            | tar -C "$STAGE_DIR/$arch/$target" -xf -
    fi
done

# 2. Merge PSL1GHT runtime + SDK from $PS3DK into the install tree at the
# root level (no nested ps3dk/ subdir).  This puts:
#   $PS3DK/ppu/lib/*    -> $STAGE_DIR/ppu/lib/*    (alongside libgcc.a)
#   $PS3DK/spu/lib/*    -> $STAGE_DIR/spu/lib/*
#   $PS3DK/ppu/include  -> $STAGE_DIR/ppu/include
#   $PS3DK/spu/include  -> $STAGE_DIR/spu/include
#   $PS3DK/{ppu,spu,base,data}_rules -> $STAGE_DIR/{ppu,spu,base,data}_rules
if [[ -d "$PS3DK" && -n "$(ls -A "$PS3DK" 2>/dev/null)" ]]; then
    say "Merging PSL1GHT runtime + SDK from $PS3DK"
    cp -a "$PS3DK/." "$STAGE_DIR/"
    # PSL1GHT (and our SDK) install host tools at $PS3DK/bin/ as native
    # Linux ELFs (sprxlinker, sometimes others).  Those have no business
    # in a Windows release zip — Windows host-tool .exe's land here via
    # --tools-zip below.  Strip any ELF that snuck in from the merge.
    if [[ -d "$STAGE_DIR/bin" ]]; then
        removed_elf=()
        while IFS= read -r f; do
            [[ -n "$f" ]] || continue
            if file -b "$f" 2>/dev/null | grep -q '^ELF '; then
                say "Removing leaked Linux binary from bin/: ${f#"$STAGE_DIR/"}"
                rm -f "$f"
                removed_elf+=("$(basename "$f")")
            fi
        done < <(find "$STAGE_DIR/bin" -maxdepth 1 -type f)
        # A bin/ symlink to one of those Linux binaries (the cgnv2elf ->
        # rsxcg2elf compatibility name) now dangles.  Drop exactly those
        # links: the Windows host-tools zip merged below ships both names as
        # .exe files.  Any other dangling link still stops the package in
        # materialize_stage_symlinks.
        while IFS= read -r -d '' l; do
            t="$(readlink "$l")"
            for r in "${removed_elf[@]}"; do
                if [[ "$t" == "$r" || "$t" == "./$r" ]]; then
                    say "Removing bin/ link to a removed Linux binary: ${l#"$STAGE_DIR/"} -> $t"
                    rm -f "$l"
                    break
                fi
            done
        done < <(find "$STAGE_DIR/bin" -maxdepth 1 -type l -print0)
    fi
else
    warn "$PS3DK is empty / unbuilt — release will ship without runtime libs (libsysbase, librt, liblv2). Run build-psl1ght.sh + build-portlibs.sh + build-sdk.sh on a native install first."
fi

# 3. portlibs (zlib, libpng, SDL2, libcurl, mbedTLS, ...).
if [[ -d "$PS3DEV/portlibs" && -n "$(ls -A "$PS3DEV/portlibs" 2>/dev/null)" ]]; then
    say "Copying portlibs from $PS3DEV/portlibs"
    cp -a "$PS3DEV/portlibs" "$STAGE_DIR/portlibs"
fi

# 4. Sample sources.  Useful enough to ship alongside the toolchain so
# users have something to build straight after install.
if [[ -d "$PS3_TOOLCHAIN_ROOT/samples" ]]; then
    say "Copying samples from $PS3_TOOLCHAIN_ROOT/samples"
    cp -a "$PS3_TOOLCHAIN_ROOT/samples" "$STAGE_DIR/samples"
    # Profiler development probes that compile the profiler's library sources
    # (sdk/libps3dkprof/src, sdk/libspurs_job): they build only inside the
    # source tree, so they are not shipped.
    for probe in profiling/ext-probe profiling/overhead-bench profiling/spurs-job-zones; do
        [[ -d "$STAGE_DIR/samples/$probe" ]] || die "dev probe samples/$probe not found: update this list"
        rm -rf -- "${STAGE_DIR:?}/samples/$probe"
    done
fi

# 5. Umbrella bin/ — ICON0.PNG + Windows host tools.
mkdir -p "$STAGE_DIR/bin"
# ICON0.PNG is not optional: ps3_add_pkg() defaults every sample's icon to it
# and FATAL_ERRORs when it is missing, so a release without it fails EVERY
# packaging sample at configure time.  This copy used to sit behind an
# `if [[ -f ... ]]` guard, which meant a missing source icon was skipped in
# silence and shipped a broken release -- the manifest rows added alongside
# this would then be the only thing catching it, and only at validation.
# Fail here instead, where the message can name the file.
[[ -f "$PS3_TOOLCHAIN_ROOT/sdk/assets/ICON0.PNG" ]] \
    || die "sdk/assets/ICON0.PNG missing — ps3_add_pkg() defaults every sample icon to it."
cp "$PS3_TOOLCHAIN_ROOT/sdk/assets/ICON0.PNG" "$STAGE_DIR/bin/ICON0.PNG"
# Also stage at sdk/assets/ICON0.PNG so cmake/ps3-self.cmake's
# ps3_add_pkg() default ICON path (${_PS3_TOOLCHAIN_ROOT}/sdk/assets/ICON0.PNG,
# which resolves to cmake/.. = $STAGE_DIR) finds it.
mkdir -p "$STAGE_DIR/sdk/assets"
cp "$PS3_TOOLCHAIN_ROOT/sdk/assets/ICON0.PNG" "$STAGE_DIR/sdk/assets/ICON0.PNG"

# 5b. CMake toolchain files + helper modules.  Samples build with
#     -DCMAKE_TOOLCHAIN_FILE="%PS3DK%\cmake\ps3-ppu-toolchain.cmake"
#     and the helpers (ps3-self.cmake, ps3-bin2s-impl.cmake) plus
#     templates/sfo.xml are pulled in via include(ps3-self) and
#     ps3_add_pkg().  Without this directory the README's quickstart
#     fails immediately with "could not load cache file ps3-ppu-toolchain.cmake".
if [[ -d "$PS3_TOOLCHAIN_ROOT/cmake" ]]; then
    say "Copying cmake/ toolchain files + helpers"
    # Merge into the directory, never copy the directory itself: the SDK
    # install can already have put files in $PS3DK/cmake (the AUTO profiler
    # package installs its three helpers there, copies of these sources), and
    # `cp -a src dest` with an existing dest nests the tree as cmake/cmake,
    # which left the package without a top-level ps3-self.cmake.
    mkdir -p "$STAGE_DIR/cmake"
    cp -a "$PS3_TOOLCHAIN_ROOT/cmake/." "$STAGE_DIR/cmake/"
    [[ -f "$STAGE_DIR/cmake/ps3-ppu-toolchain.cmake" && -f "$STAGE_DIR/cmake/ps3-self.cmake" \
       && ! -e "$STAGE_DIR/cmake/cmake" ]] \
        || die "staged cmake/ is not the toolchain directory (missing ps3-ppu-toolchain.cmake or ps3-self.cmake, or a nested cmake/cmake)"
else
    warn "$PS3_TOOLCHAIN_ROOT/cmake missing — release will ship without CMake toolchain files; samples won't build out of the box."
fi

# Source-tree files referenced by cmake/ps3-self.cmake's freshness probe
# (introduced in 9446214 'sdk install: atomic owner of stage + freshness gate
# in ps3-self'). The probe runs ${_PS3_TOOLCHAIN_ROOT}/scripts/version.sh and
# SHA-compares ${_PS3_TOOLCHAIN_ROOT}/sdk/include/sysutil/video.h against
# ${PS3DK}/ppu/include/sysutil/video.h. In the installed Windows package
# layout (cmake/ at the root), _PS3_TOOLCHAIN_ROOT and PS3DK both resolve
# to the install root, so these source files must live at PS3DK/scripts/
# and PS3DK/sdk/include/ for the probe to even attempt running.
# Known limitation: cmake's execute_process cannot natively run a .sh on
# Windows (no shebang handling); the probe still trips on pure-Windows
# hosts without Git Bash / MSYS2 in CMake's path. Tracked for follow-up.
say "Staging source files needed by cmake freshness probe (ps3-self.cmake)"
mkdir -p "$STAGE_DIR/scripts" "$STAGE_DIR/sdk"
if [[ -f "$PS3_TOOLCHAIN_ROOT/scripts/version.sh" ]]; then
    install -m 0755 "$PS3_TOOLCHAIN_ROOT/scripts/version.sh" "$STAGE_DIR/scripts/version.sh"
fi
# ps3_add_debug_rpcs3() runs these from <root>/scripts.
for launcher in ps3dk-debug-rpcs3.ps1 ps3dk-debug-rpcs3.sh; do
    [[ -f "$PS3_TOOLCHAIN_ROOT/scripts/$launcher" ]] \
        || die "scripts/$launcher missing (needed by ps3_add_debug_rpcs3)"
    install -m 0755 "$PS3_TOOLCHAIN_ROOT/scripts/$launcher" "$STAGE_DIR/scripts/$launcher"
done
if [[ -d "$PS3_TOOLCHAIN_ROOT/sdk/include" ]]; then
    mkdir -p "$STAGE_DIR/sdk/include"
    cp -a "$PS3_TOOLCHAIN_ROOT/sdk/include/." "$STAGE_DIR/sdk/include/"
fi

# Check the entire loader source set against the checkout, including headers.
for src in "$PS3_TOOLCHAIN_ROOT"/cmake/ps3-loader-{hook.cmake,main.c} \
           "$PS3_TOOLCHAIN_ROOT"/tools/ps3dk-run/{hook-check.py,hook-check.ps1,{hook,common}/*.{c,h}}; do
    file=${src#"$PS3_TOOLCHAIN_ROOT"/}
    [[ -f "$STAGE_DIR/$file" ]] || die "missing loader hook file: $file"
done

for lib in tools/ps3dk-run/lib/{,lp64/}libps3dk_run_hook.a; do
    [[ -s "$STAGE_DIR/$lib" ]] || die "missing loader hook archive: $lib"
done

# tools/psgl: samples reference the GLSL translator by a source-tree-relative
# path (hello-psgl-glsl-object's CMakeLists uses ../../../tools/psgl/), which
# resolves to <package-root>/tools/psgl for an extracted release.  It was never
# staged, so that sample failed on every Windows install with "missing and no
# known rule to make it".  Found by the first full sample sweep; an archive
# manifest cannot see a missing script, only the sweep can.
if [[ -d "$PS3_TOOLCHAIN_ROOT/tools/psgl" ]]; then
    say "Staging tools/psgl (GLSL translator used by bundled samples)"
    mkdir -p "$STAGE_DIR/tools"
    cp -a "$PS3_TOOLCHAIN_ROOT/tools/psgl" "$STAGE_DIR/tools/psgl"
fi

# tests/regression/spurs-suite: samples/spurs/spurs-status builds every suite
# row into one program and includes the suite by a source-tree-relative path
# (../../../tests/regression/spurs-suite), so the suite ships at the same
# place.  Found by the v0.18.0 sample sweep.
if [[ -d "$PS3_TOOLCHAIN_ROOT/tests/regression/spurs-suite" ]]; then
    say "Staging tests/regression/spurs-suite (used by samples/spurs/spurs-status)"
    mkdir -p "$STAGE_DIR/tests/regression"
    cp -a "$PS3_TOOLCHAIN_ROOT/tests/regression/spurs-suite" "$STAGE_DIR/tests/regression/spurs-suite"
    rm -rf "$STAGE_DIR/tests/regression/spurs-suite/build"
fi

# 4. Host tools zip (from CI's build-host-tools-windows job) OR locally
#    cross-built tools staged at $STAGE_HOST_TOOLS_BIN by
#    scripts/build-host-tools-windows.sh.  CI takes the zip path; local
#    runs typically use the staged dir.
STAGE_HOST_TOOLS_BIN="$PS3_TOOLCHAIN_ROOT/stage/host-tools-windows/bin"
if [[ -n "$TOOLS_ZIP" ]]; then
    [[ -f "$TOOLS_ZIP" ]] || die "Tools zip not found: $TOOLS_ZIP"
    say "Merging Windows host tools from $TOOLS_ZIP"
    local_tmp="$(mktemp -d)"
    trap '[[ -n "${local_tmp:-}" ]] && rm -rf "$local_tmp"' EXIT
    unzip -q "$TOOLS_ZIP" -d "$local_tmp"
    # The CI tools zip stages a top-level "ps3-sdk-tools-VERSION-windows-x86_64/bin/"
    # — find any nested bin/ directory and merge its contents.
    local_bin="$(find "$local_tmp" -type d -name bin | head -1)"
    if [[ -n "$local_bin" ]]; then
        cp -a "$local_bin/." "$STAGE_DIR/bin/"
    else
        warn "Tools zip $TOOLS_ZIP has no bin/ subdir — skipping merge"
    fi
elif [[ -d "$STAGE_HOST_TOOLS_BIN" && -n "$(ls -A "$STAGE_HOST_TOOLS_BIN" 2>/dev/null)" ]]; then
    say "Merging Windows host tools from $STAGE_HOST_TOOLS_BIN (local cross-build)"
    cp -a "$STAGE_HOST_TOOLS_BIN/." "$STAGE_DIR/bin/"
else
    warn "No --tools-zip provided and $STAGE_HOST_TOOLS_BIN is empty.  The release zip will ship without rsx-cg-compiler.exe / make_self.exe / nidgen.exe / etc.  Either run scripts/build-host-tools-windows.sh first (to populate the staged dir), or pass --tools-zip=PATH pointing at release.yml's build-host-tools-windows artifact."
fi

# ---------------------------------------------------------------------------
# Short tool names: ppu-gcc.exe, ppu-ld.exe, spu-gcc.exe, ...
# ---------------------------------------------------------------------------
# ppu_rules, spu_rules and third-party PSL1GHT Makefiles call the toolchain
# by these names; on Linux they are symlinks.  Each one here is a copy of
# tool-alias.exe, which starts the powerpc64-ps3-elf-* / spu-elf-* program
# of the same tool beside it.  tool-alias.exe itself does not ship in bin/.
stage_tool_aliases() {
    local alias_exe="$STAGE_DIR/bin/tool-alias.exe"
    [[ -f "$alias_exe" ]] || die "bin/tool-alias.exe missing: run scripts/build-host-tools-windows.sh (or use a tools zip that has it)"
    local n=0 dir long short tool
    for dir in ppu spu; do
        if [[ "$dir" == ppu ]]; then long="powerpc64-ps3-elf-"; else long="spu-elf-"; fi
        for tool in "$STAGE_DIR/$dir/bin/$long"*.exe; do
            [[ -f "$tool" ]] || continue
            short="$STAGE_DIR/$dir/bin/$dir-$(basename "$tool" | sed "s/^$long//")"
            rm -f "$short"
            cp "$alias_exe" "$short"
            n=$((n + 1))
        done
    done
    rm -f "$alias_exe"

    # GNU make is a FALLBACK: it lives in make/bin, outside the directories
    # setup.cmd always puts on PATH, and setup.cmd adds it only when no make
    # is found already.
    [[ -f "$STAGE_DIR/bin/make.exe" ]] || die "bin/make.exe missing: run scripts/build-host-tools-windows.sh (or use a tools zip that has it)"
    mkdir -p "$STAGE_DIR/make/bin"
    mv -f "$STAGE_DIR/bin/make.exe" "$STAGE_DIR/make/bin/make.exe"
    [[ -f "$STAGE_DIR/ppu/bin/ppu-gcc.exe" && -f "$STAGE_DIR/spu/bin/spu-gcc.exe" ]] \
        || die "short tool names were not staged (ppu-gcc.exe / spu-gcc.exe missing)"
    say "Staged $n ppu-*/spu-* short tool names"
}
stage_tool_aliases

# gcc -mprx runs prx-gen as its linker and looks for it beside ld.
[[ -f "$STAGE_DIR/bin/prx-gen.exe" ]] || die "bin/prx-gen.exe missing: run scripts/build-host-tools-windows.sh (or use a tools zip that has it)"
cp "$STAGE_DIR/bin/prx-gen.exe" "$STAGE_DIR/ppu/powerpc64-ps3-elf/bin/prx-gen.exe"

# ---------------------------------------------------------------------------
# Strip debug sections out of every shipped Windows .exe.
# ---------------------------------------------------------------------------
# The PPU/SPU GCC frontends ship their host .exe with full debug info: on an
# installed v0.29.0, ppu's cc1.exe is 552 MB, of which only ~31 MB is code /
# read-only data and the remaining ~520 MB is .debug_* / .dwo sections.  The
# same holds for cc1plus, lto1 and lto-dump under both PPU and SPU, and for
# the gcc / g++ drivers.  Those debug sections are what makes the release zip
# multi-gigabyte, and they carry the host build path (__FILE__ / DWARF) that
# leakscan row B reports: the -ffile-prefix-map in the build maps the build
# ROOT, but the repo check-out ($PS3_TOOLCHAIN_ROOT) was not mapped for the
# toolchain .exe, so a raw path string survived in the DWARF.
#
# This is a PE file, so it must be stripped with the x86_64-w64-mingw32 strip
# (the same cross strip the host-tools job uses) — the powerpc64-ps3-elf /
# spu-elf strips cannot read it.  --strip-debug removes the debugging sections
# and keeps the symbol table, which is the safe choice for the drivers.  We
# refuse to ship a release with an unstripped (leaking) .exe: strip is fatal
# on failure rather than best-effort.  Target code is untouched — this only
# matches *.exe, never the .a / .o / .elf target libraries or the LV2 crt
# files, which are PPU/SPU PowerPC ELFs a mingw strip would reject.
strip_toolchain_exes() {
    local strip_bin="x86_64-w64-mingw32-strip"
    command -v "$strip_bin" >/dev/null 2>&1 \
        || die "$strip_bin not on PATH — cannot strip the shipped .exe (install mingw-w64 in the packaging job)"

    say "Stripping debug sections from the shipped Windows .exe"
    local exe n=0
    while IFS= read -r -d '' exe; do
        [[ -n "$exe" ]] || continue
        # strip rewrites the PE header and stamps SOURCE_DATE_EPOCH (or the
        # current time) into its TimeDateStamp; 0 keeps the link-time zero that
        # --no-insert-timestamp gave the file, so releases stay byte-identical.
        if ! SOURCE_DATE_EPOCH=0 "$strip_bin" --strip-debug "$exe"; then
            die "strip failed on ${exe#"$STAGE_DIR"/} — refusing to ship an unstripped (potentially leaking) executable"
        fi
        n=$((n + 1))
    done < <(find "$STAGE_DIR" -type f -name '*.exe' -print0)
    say "Stripped $n .exe file(s) (debug sections removed)"
}
strip_toolchain_exes

# ---------------------------------------------------------------------------
# Symlink materialization (Windows releases must contain ZERO symlink entries)
# ---------------------------------------------------------------------------
# sdk/Makefile and scripts/build-cell-stub-archives.sh install several stub
# aliases as symlinks (libdbgfont_gcm.a in both ilp32 and lp64,
# plus libgcm_sys.a, libio.a, libusb.a).  cp -a above preserves them into the
# stage tree.  That is correct for a Linux source-tree install and wrong for a
# Windows release: Explorer's built-in extractor and stock 7-Zip do not create
# NTFS symlinks, so an alias shipped as a link arrives as a stub file or not at
# all, and samples that link -lsysutil / -lgcm_sys / -lio fail at link time with
# no actionable error.
#
# Fix the class, not the instance: dereference every symlink in the stage tree
# rather than enumerating known aliases, so a new alias added later cannot
# silently regress the package.  cp -a preserves symlinks *inside* a copied
# directory, hence the convergence loop.
materialize_stage_symlinks() {
    say "Materializing symlinks in the Windows stage tree"
    local pass=0 total=0 n link target stage_real
    # readlink -f / find -printf are GNU-isms.  This script runs under WSL /
    # Linux only (it cross-builds a Windows zip); do not "port" them to BSD.
    stage_real="$(readlink -f "$STAGE_DIR")"
    while :; do
        n=0
        while IFS= read -r -d '' link; do
            target="$(readlink -f "$link" 2>/dev/null || true)"
            if [[ -z "$target" || ! -e "$target" ]]; then
                die "Dangling symlink in stage tree: ${link#"$STAGE_DIR"/} -> $(readlink "$link")"
            fi
            # readlink -f happily escapes the stage tree, which would vendor a
            # file from the build prefix into the release with no trace.  Warn
            # loudly and name the source rather than doing it silently.
            if [[ "$target" != "$stage_real"/* ]]; then
                warn "Symlink target outside the stage tree: ${link#"$STAGE_DIR"/} -> $target (vendoring it into the release)"
            fi
            rm -rf "$link"
            cp -a "$target" "$link"
            n=$((n + 1))
        done < <(find "$STAGE_DIR" -type l -print0)
        total=$((total + n))
        [[ "$n" -eq 0 ]] && break
        pass=$((pass + 1))
        if [[ "$pass" -ge 8 ]]; then
            die "Symlink materialization did not converge after $pass passes"
        fi
    done
    say "Materialized $total symlink(s) as regular files"
}

validate_windows_release_payload() {
    say "Validating Windows release payload"

    local missing=0

    # Required artifacts come from cmake/ps3-required-artifacts.txt, the single
    # source of truth shared with cmake/ps3-self.cmake's freshness probe.  These
    # two lists drifted before: the packager validated only flat ppu/lib stubs
    # while the probe also required lp64 variants, liblv2.a, librsx.a and
    # cell/sdk_version.h, so a release could validate clean and then fail the
    # user at configure time.  Do not re-inline these lists.
    local manifest="$PS3_TOOLCHAIN_ROOT/cmake/ps3-required-artifacts.txt"
    [[ -f "$manifest" ]] || die "Required-artifact manifest missing: $manifest"

    local required_bins=() required_paths=() alias_rows=() optional_paths=()
    local _cat _path _target
    while read -r _cat _path _target; do
        [[ -z "$_cat" || "$_cat" == \#* ]] && continue
        case "$_cat" in
            host_bin)
                required_bins+=("${_path#bin/}")
                required_paths+=("$_path")
                ;;
            host_file|ppu_stub|sdk_core)
                required_paths+=("$_path")
                ;;
            ppu_bin)
                # A Windows PPU tool executable that ships in the final package
                # only (not the host-tools archive): required in the staged tree.
                required_paths+=("$_path")
                ;;
            alias)
                [[ -n "$_target" ]] || die "alias row without a target in $manifest: $_path"
                alias_rows+=("$_path|$_target")
                ;;
            spu_lib)
                required_paths+=("$_path")
                ;;
            optional)
                # Shipped but not required.  Tracked so the two-sided check below
                # can insist every shipped archive is either promised or
                # consciously optional.
                optional_paths+=("$_path")
                ;;
            *)
                # Die, don't warn: a typo'd category would otherwise validate as
                # nothing at all, which is how a required artifact goes missing
                # without anyone noticing.
                die "Unknown category '$_cat' in $manifest: $_path"
                ;;
        esac
    done < "$manifest"

    [[ "${#required_paths[@]}" -gt 0 ]] || die "No required artifacts parsed from $manifest"
    say "  ${#required_paths[@]} required artifacts from $(basename "$manifest")"

    for rel in "${required_paths[@]}"; do
        if [[ ! -f "$STAGE_DIR/$rel" ]]; then
            warn "Missing required artifact: $rel"
            missing=1
        fi
    done

    # Stub aliases: materialize_stage_symlinks() has already dereferenced these
    # into real files, so in a Windows package the alias must be byte-identical
    # to its target.  A symlink here would mean materialization was skipped.
    local _arow _apath _atarget _adir
    for _arow in "${alias_rows[@]}"; do
        _apath="${_arow%%|*}"
        _atarget="${_arow##*|}"
        _adir="$(dirname "$STAGE_DIR/$_apath")"
        if [[ -L "$STAGE_DIR/$_apath" ]]; then
            warn "Stub alias is still a symlink (Windows extractors cannot restore it): $_apath"
            missing=1
        elif [[ ! -f "$STAGE_DIR/$_apath" ]]; then
            warn "Missing stub alias: $_apath (expected a copy of $_atarget)"
            missing=1
        elif [[ ! -f "$_adir/$_atarget" ]]; then
            warn "Stub alias target missing: $_apath -> $_atarget"
            missing=1
        elif ! cmp -s "$STAGE_DIR/$_apath" "$_adir/$_atarget"; then
            warn "Stub alias is not byte-identical to its target: $_apath != $_atarget"
            missing=1
        fi
    done

    if [[ ! -f "$STAGE_DIR/bin/cg.dll" ]]; then
        warn "Optional legacy Cg runtime not staged: bin/cg.dll. cgcomp.exe may not run, but rsx-cg-compiler.exe is packaged and is the supported shader compiler."
    fi


    if command -v file >/dev/null 2>&1; then
        for exe in "${required_bins[@]}"; do
            [[ -f "$STAGE_DIR/bin/$exe" ]] || continue
            if file -b "$STAGE_DIR/bin/$exe" | grep -q '^ELF '; then
                warn "Windows release contains Linux ELF in bin/$exe"
                missing=1
            fi
        done
        # No host ELF anywhere: target code (PowerPC / SPU ELF) is fine,
        # an x86-64 ELF is a Linux tool that leaked into the Windows tree.
        while IFS= read -r f; do
            [[ -n "$f" ]] || continue
            if file -b "$f" | grep -q '^ELF .*x86-64'; then
                warn "Windows release contains a Linux x86-64 ELF: ${f#"$STAGE_DIR/"}"
                missing=1
            fi
        done < <(find "$STAGE_DIR" -type f -size +1k)
    fi


    # Zero symlink entries: materialize_stage_symlinks() runs before this, so
    # anything still a link means a new alias slipped past it.  Explorer and
    # stock 7-Zip do not create NTFS symlinks, so shipping one produces a stub
    # file and an unactionable ld error at the user's first build.
    while IFS= read -r stray; do
        [[ -n "$stray" ]] || continue
        warn "Symlink left in Windows stage tree (must be a real file): $stray"
        missing=1
    done < <(find "$STAGE_DIR" -type l -printf '%P\n' 2>/dev/null)
    # TWO-SIDED: the loop above proves manifest subset of stage (catches
    # omissions).  This proves stage subset of manifest (catches additions
    # nobody promised).  Without it, both lists can be short at once -- which is
    # exactly how 69 sample-linked archives, librt.a included, went unvalidated.
    # The lp64 globs are not decorative: the original flat globs meant nothing
    # under ppu/lib/lp64/ was ever accounted, so an lp64 archive could ship
    # unpromised -- or vanish while its ilp32 twin passed.  Accounting is by
    # BASENAME, so a twinned archive is covered by its existing manifest row;
    # only a genuinely new (or lp64-only) archive needs a row of its own.
    local _acct _b
    _acct="$(awk '$1=="ppu_stub"||$1=="spu_lib"||$1=="sdk_core"||$1=="alias"||$1=="optional"{n=split($2,q,"/");print q[n]}' "$manifest" | sort -u)"
    for _b in "$STAGE_DIR"/ppu/lib/*.a "$STAGE_DIR"/ppu/lib/lp64/*.a \
              "$STAGE_DIR"/spu/lib/*.a "$STAGE_DIR"/spu/lib/lp64/*.a; do
        [[ -e "$_b" ]] || continue
        if ! grep -qxF "$(basename "$_b")" <<< "$_acct"; then
            warn "Shipped archive is neither required nor marked optional in $(basename "$manifest"): ${_b#"$STAGE_DIR"/}"
            missing=1
        fi
    done

    # The sample-linked rows are DERIVED; fail if a sample started linking
    # something the manifest does not promise.  A frozen list goes stale.
    # Invoked via bash, not executed: a Windows checkout drops the exec bit, and
    # an [[ -x ]] guard would then SKIP this check and validate the release
    # clean.  Absence is fatal rather than skippable for the same reason.
    local _gen="$PS3_TOOLCHAIN_ROOT/scripts/gen-required-artifacts.sh"
    [[ -f "$_gen" ]] || die "Missing $_gen — required-artifact coverage cannot be verified."
    if ! bash "$_gen" "$STAGE_DIR" --check; then
        warn "Required-artifact manifest no longer covers what the bundled samples link."
        missing=1
    fi

    [[ "$missing" -eq 0 ]] || die "Windows release payload is incomplete. Run scripts/build-cell-stub-archives.sh and provide the complete Windows host-tools artifact via --tools-zip, or run scripts/build-host-tools-windows.sh before packaging."
}

materialize_stage_symlinks
validate_windows_release_payload

# 5. setup.cmd: a one-shot environment activator for Windows users.
cat > "$STAGE_DIR/setup.cmd" <<'EOF'
@echo off
REM PS3 Custom Toolchain — Windows environment activator.
REM
REM First run: prints instructions if PS3DK isn't set yet.
REM Once PS3DK is set (typically via "setx" at user scope), subsequent
REM runs prepend the toolchain bin dirs to %PATH% for the current shell
REM and export PS3DEV / PSL1GHT as in-session aliases for code that
REM still reads those names.
setlocal enabledelayedexpansion

if not defined PS3DK (
    echo.
    echo PS3 Custom Toolchain — environment not yet configured.
    echo PS3DK is not set.
    echo.
    echo Set it permanently for your user account.  Open a regular cmd
    echo window ^(NOT this one^) and run:
    echo.
    echo     setx PS3DK "%~dp0."
    echo.
    echo PS3DK should point at the extracted release root ^(this directory^).
    echo The PPU GCC driver reads it via getenv^(^) in its link spec, and
    echo -L resolves against %%PS3DK%%\ppu\lib at link time.
    echo.
    echo "setx" writes to the registry but does NOT update the current
    echo shell.  Open a NEW terminal afterwards and re-run setup.cmd to
    echo prepend the toolchain bin dirs to PATH for that session.
    echo.
    exit /b 1
)

REM Stale-install guard.  The archive root is versioned, so an upgrade lands
REM in a NEW directory while %PS3DK% (setx'd at user scope) still names the
REM OLD one.  Before this check, setup.cmd from the fresh extract silently
REM activated the old root - the new extraction was ignored with no message.
REM Compare the directory this script lives in against %PS3DK%; on mismatch,
REM activate THIS directory for the session and say so loudly with the exact
REM setx line, never the stale root.  A matching install stays silent.
set "_here=%~dp0"
if "%_here:~-1%"=="\" set "_here=%_here:~0,-1%"
set "_cfg=%PS3DK%"
if "%_cfg:~-1%"=="\" set "_cfg=%_cfg:~0,-1%"
if /I not "%_here%"=="%_cfg%" (
    echo.
    echo WARNING: PS3DK points at a DIFFERENT install than this setup.cmd:
    echo     PS3DK      = %PS3DK%
    echo     this file  = %_here%
    echo Activating THIS directory for the current session only.  To make it
    echo permanent, open a regular cmd window and run:
    echo.
    echo     setx PS3DK "%_here%"
    echo.
    echo then open a new terminal and re-run setup.cmd.
    echo.
)
set "PS3DK=%_here%"

REM The PSL1GHT-style Makefile path (ppu_rules, base_rules) runs its recipes
REM through a POSIX sh with sed, mkdir -p, rm, cp and uname.  The package
REM ships a fallback make (see below); sh and those tools come from Git for Windows,
REM whose usr\bin is APPENDED to PATH (after everything else, so its find
REM and sort do not shadow the Windows ones).  Without it, stop here and
REM say how to get it.
set "_gitusr="
where sh.exe 1>nul 2>nul && where sed.exe 1>nul 2>nul && set "_gitusr=present"
if not defined _gitusr for /f "delims=" %%G in ('where git.exe 2^>nul') do (
    if not defined _gitusr if exist "%%~dpG..\usr\bin\sh.exe" set "_gitusr=%%~dpG..\usr\bin"
    if not defined _gitusr if exist "%%~dpG..\..\usr\bin\sh.exe" set "_gitusr=%%~dpG..\..\usr\bin"
)
if not defined _gitusr if exist "%ProgramFiles%\Git\usr\bin\sh.exe" set "_gitusr=%ProgramFiles%\Git\usr\bin"
if not defined _gitusr if exist "%LOCALAPPDATA%\Programs\Git\usr\bin\sh.exe" set "_gitusr=%LOCALAPPDATA%\Programs\Git\usr\bin"
if not defined _gitusr (
    echo.
    echo MISSING: Git for Windows.  The Makefile build path needs its sh, sed,
    echo mkdir, rm, cp and uname.  Install it, open a new terminal and re-run
    echo setup.cmd:
    echo.
    echo     winget install --id Git.Git -e
    echo.
    exit /b 1
)
set "_addpath="
if not "%_gitusr%"=="present" set "_addpath=;%_gitusr%"

REM make: use the one already on PATH (or in Git for Windows' usr\bin) when
REM there is one; only otherwise append the GNU make this package ships in
REM make\bin.
set "_make=bundled"
where make.exe 1>nul 2>nul && set "_make=existing"
if "%_make%"=="bundled" if not "%_gitusr%"=="present" if exist "%_gitusr%\make.exe" set "_make=existing"
if "%_make%"=="bundled" set "_addpath=%_addpath%;%PS3DK%\make\bin"

REM PS3DEV and PSL1GHT are back-compat aliases — code that still reads
REM them sees the same install root.  We export at the parent shell
REM scope only for this session; permanent setx is optional.  Windows
REM tolerates double-separator paths (...\\ppu\\bin) so we don't bother
REM trimming a trailing backslash off PS3DK.
REM PS3DEV and PSL1GHT get FORWARD slashes: ppu_rules puts them in recipe
REM lines that run through sh (e.g. sfo -f $(PS3DEV)/bin/sfo.xml), and sh
REM strips backslashes, turning C:\x\y into C:xy.  Windows programs accept
REM C:/x/y.  PS3DK keeps its native form for the GCC link spec.
endlocal & set "PS3DK=%PS3DK%" & set "PATH=%PS3DK%\bin;%PS3DK%\ppu\bin;%PS3DK%\spu\bin;%PATH%%_addpath%" & set "PS3DEV=%PS3DK:\=/%" & set "PSL1GHT=%PS3DK:\=/%"
echo PS3DK:   %PS3DK%
echo PS3DEV:  %PS3DEV%   ^(in-session alias^)
echo PSL1GHT: %PSL1GHT%   ^(in-session alias^)
echo Toolchain bin dirs prepended to PATH for this session.
for /f "delims=" %%M in ('where make.exe 2^>nul') do if not defined _makeshown set "_makeshown=1" & echo make:    %%M
set "_makeshown="
echo.
where powerpc64-ps3-elf-gcc.exe 1>nul 2>nul && powerpc64-ps3-elf-gcc.exe --version
where spu-elf-gcc.exe            1>nul 2>nul && spu-elf-gcc.exe            --version

REM One line per tool either build path needs.  make and the ppu-/spu- names
REM ship in the package, sh and sed come from Git for Windows (checked
REM above); cmake and ninja are needed only for CMake projects and samples.
echo Build tools:
for %%T in (make ppu-gcc spu-gcc sh sed cmake ninja) do (
    where %%T.exe 1>nul 2>nul && (echo     %%T OK) || (echo     %%T MISSING)
)
where cmake.exe 1>nul 2>nul || echo   CMake projects need cmake:  winget install --id Kitware.CMake -e
where ninja.exe 1>nul 2>nul || echo   CMake projects need ninja:  winget install --id Ninja-build.Ninja -e

REM The checks above leave ERRORLEVEL at 1 when an optional tool (cmake,
REM ninja) is missing; that is a report, not a failure, so `setup.cmd && ...`
REM must still go on.  Only a missing Git for Windows fails (exit /b 1 above).
exit /b 0

EOF
# cmd.exe parses .cmd/.bat files line by line and is line-ending-sensitive
# — Unix LF endings cause "REM" to be read as a partial token and
# enabledelayedexpansion doesn't kick in.  Convert to CRLF.
sed -i 's/$/\r/' "$STAGE_DIR/setup.cmd"

# 6. README + bundled changelog.
cat > "$STAGE_DIR/README.txt" <<EOF
PS3 Custom Toolchain — ${VERSION}, windows-x86_64

This archive bundles a ready-to-use PS3 toolchain for Windows hosts,
cross-built from Linux to ${HOST_TRIPLE}.

Layout (everything below is anchored at %PS3DK% once installed):
  bin\\               Host tools (rsx-cg-compiler.exe, sprxlinker.exe,
                      nidgen.exe, ...) + ICON0.PNG
  ppu\\bin\\          powerpc64-ps3-elf-{gcc,g++,as,ld,...}.exe, and the
                      short names ppu-gcc.exe, ppu-ld.exe, ... that
                      PSL1GHT-style Makefiles call (spu\\bin\\ likewise)
  ppu\\lib\\          libsysbase, libc, librt, liblv2, libgcm, libio,
                      libsysutil*, libfont, ... (PSL1GHT + SDK runtime)
                      + libgcc.a (toolchain) under lib\\gcc\\powerpc64-ps3-elf\\
  ppu\\powerpc64-ps3-elf\\
                      Target sysroot — newlib libc/libm, libstdc++,
                      lv2-crt0.o, lv2.ld linker script
  ppu\\include\\      PSL1GHT + SDK PPU headers (cell/*.h, sys/*.h, etc.)
  spu\\               Same shape as ppu\\, for spu-elf
  cmake\\             CMake toolchain files + helpers
                      (ps3-ppu-toolchain.cmake, ps3-spu-toolchain.cmake,
                      ps3-self.cmake, ps3-bin2s-impl.cmake, templates\\)
  ppu_rules           PSL1GHT-style Makefile fragments (Makefile build path;
                      needs Git for Windows for sh, sed, rm, ...)
  spu_rules
  base_rules
  data_rules
  make\\bin\\         GNU make, put on PATH by setup.cmd only when no make
                      is installed already
  portlibs\\          zlib, libpng, SDL2, libcurl, mbedTLS, ...
  samples\\           Source for hello-ppu, hello-spu, cellGcm,
                      Spurs, sysutil, etc.  Build with CMake — see below.
  setup.cmd           Environment activator (prepends toolchain bins to PATH)
  README.txt
  CHANGELOG.md

Quick start:
  1. Extract this archive somewhere stable.  The path you pick is the
     value of %PS3DK% — pick whatever you like (e.g. C:\\PS3DK\\,
     D:\\dev\\ps3dk\\, %USERPROFILE%\\ps3dk\\, ...).
  2. Set PS3DK permanently for your user account.  In a regular cmd
     window run (substituting the path you extracted to):
         setx PS3DK "C:\\path\\to\\extracted\\PS3DK"
     The PPU GCC driver reads this via getenv() at link time and
     resolves -L against %PS3DK%\\ppu\\lib.
  3. Open a NEW terminal so the setx value takes effect, then:
         cd "%PS3DK%"
         setup.cmd
     This prepends bin\\, ppu\\bin\\ and spu\\bin\\ to PATH and exports
     PS3DEV / PSL1GHT as in-session aliases (some legacy code paths
     still read those names).
  4. powerpc64-ps3-elf-gcc.exe --version    (-> 16.2.1)
     spu-elf-gcc.exe            --version    (-> 16.2.1)

Building the samples (CMake — recommended):
  Samples build with CMake.  You need cmake (3.20+) and a generator on
  PATH.  Common picks: Ninja, "MinGW Makefiles", or "Unix Makefiles"
  (under MSYS2 / Git Bash).  None of these ship in this archive; install
  via "choco install cmake ninja", the Visual Studio installer's
  optional CMake/Ninja components, MSYS2 (https://www.msys2.org/), or
  any equivalent.

  Each sample is a standalone CMake project.  From a cmd shell after
  running %PS3DK%\\setup.cmd (replace -G with whichever generator you
  installed):

      cd "%PS3DK%\\samples\\toolchain\\hello-ppu-c++17"
      cmake -S . -B cmake-build ^
            -DCMAKE_TOOLCHAIN_FILE="%PS3DK%\\cmake\\ps3-ppu-toolchain.cmake" ^
            -G Ninja
      cmake --build cmake-build

  Each sample produces three artefacts under its build directory:
  cmake-build\<name>.elf (raw PPU ELF), cmake-build\<name>.self (CEX-signed
  for RPCS3 + signed hardware), and cmake-build\<name>.fake.self (fake-signed
  for CFW hardware).  Run on RPCS3 with:
      rpcs3 --no-gui cmake-build\<name>.self

  To restore the legacy layout where outputs land next to CMakeLists.txt,
  set(PS3_SELF_OUTPUT_DIRECTORY "\${CMAKE_CURRENT_SOURCE_DIR}") in CMakeLists.txt
  or pass OUTPUT_DIRECTORY "\${CMAKE_CURRENT_SOURCE_DIR}" to ps3_add_self/ps3_add_prx.

  For standalone SPU work, swap in cmake\\ps3-spu-toolchain.cmake.

Direct toolchain invocation (no CMake):
  The toolchain itself (gcc.exe / g++.exe / ld.exe etc.) does NOT
  require any extra tools.  Standalone compile + link from cmd or
  PowerShell works fine:
      powerpc64-ps3-elf-gcc.exe -O2 hello.c -o hello.elf

  The full strip + sprxlinker + make_self / fself signing chain is
  documented in the project README's "Manual / direct toolchain
  invocation (no CMake)" section.

See https://github.com/FirebirdTA01/PS3_Custom_Toolchain for full docs.
EOF

if [[ -f "$PS3_TOOLCHAIN_ROOT/CHANGELOG.md" ]]; then
    cp "$PS3_TOOLCHAIN_ROOT/CHANGELOG.md" "$STAGE_DIR/CHANGELOG.md"
fi

# 7. Zip + sha256.
say "Creating $ZIP_PATH"
rm -f "$ZIP_PATH" "$ZIP_PATH.sha256"
# No -y: materialize_stage_symlinks() has already dereferenced every alias into
# a real file, so there are no symlinks left to preserve.  Storing them as
# symlink entries was the bug -- Explorer and stock 7-Zip do not create NTFS
# symlinks, so libsysutil.a / libgcm_sys.a / libio.a arrived as stubs and
# -lsysutil / -lgcm_sys / -lio failed at the user's first build.
# Normalise every staged mtime to (release commit time - 24 h) before zipping.
# zip stores DOS times as ZONE-LESS local time (the runner is UTC) plus a
# 0x5455 UTC extra field; tar/7-Zip honour the extra field but .NET
# Expand-Archive and Explorer do not, so a user west of UTC extracting within
# hours of the build got files from the future and Ninja looped on a dirty
# manifest (v0.11.15, 2026-08-30).  A stamp a day behind the commit is in the
# past in every zone and makes the archive reproducible.
stamp=$(( $(git -C "$PS3_TOOLCHAIN_ROOT" log -1 --format=%ct HEAD) - 86400 ))
find "$OUTPUT_DIR/$STAGE_NAME" -exec touch -h -d "@$stamp" {} +
say "staged mtimes normalised to $(date -u -d "@$stamp" +%Y-%m-%dT%H:%MZ) (commit time - 24 h)"
(cd "$OUTPUT_DIR" && zip -r -q -9 "$STAGE_NAME.zip" "$STAGE_NAME")
# The contract is zero symlink entries in the ZIP -- the stage-tree assertion
# above checks the inputs, this checks the artifact users actually receive.
assert_zip_has_no_symlinks() {
    local zip="$1"
    if command -v python3 >/dev/null 2>&1; then
        python3 - "$zip" <<'PY' || die "Windows release zip contains symlink entries (Explorer/7-Zip will not materialize them)"
import stat, sys, zipfile
bad = [i.filename for i in zipfile.ZipFile(sys.argv[1]).infolist()
       if stat.S_ISLNK(i.external_attr >> 16)]
for name in bad:
    print("  symlink entry in zip: %s" % name, file=sys.stderr)
sys.exit(1 if bad else 0)
PY
    elif command -v zipinfo >/dev/null 2>&1; then
        if zipinfo -1 -l "$zip" >/dev/null 2>&1 && zipinfo "$zip" | grep -q '^l'; then
            zipinfo "$zip" | grep '^l' >&2
            die "Windows release zip contains symlink entries (Explorer/7-Zip will not materialize them)"
        fi
    else
        warn "Neither python3 nor zipinfo available; cannot verify the zip is symlink-free."
    fi
}
assert_zip_has_no_symlinks "$ZIP_PATH"

(cd "$OUTPUT_DIR" && sha256sum "$STAGE_NAME.zip" > "$STAGE_NAME.zip.sha256")

# ---------------------------------------------------------------------------
# Final gate on the staged tree.
#
# Everything above proves the packaging step did what it was told.  It cannot
# tell whether an EARLIER phase was skipped: a re-package without build-sdk.sh
# ships mismatched version stamps, and one without build-runtime-lv2.sh ships
# a librt.a missing the fixes the CHANGELOG describes.  Both happened during
# the v0.11.0 cut and both got past every check that existed at the time.
#
# check-release-tree.sh asserts stamp agreement, ON_TAG, and the presence of
# specific symbols in specific archives.  It runs LAST and it is fatal: a tree
# that fails it must not become a zip anyone can mistake for a release.
# ---------------------------------------------------------------------------
GATE_NM="${PS3_NM:-}"
if [[ -z "$GATE_NM" ]]; then
    for cand in "$PS3_TOOLCHAIN_ROOT/stage/ps3dev/ppu/bin/powerpc64-ps3-elf-nm" \
                "$(command -v powerpc64-ps3-elf-nm 2>/dev/null || true)"; do
        [[ -n "$cand" && -x "$cand" ]] && { GATE_NM="$cand"; break; }
    done
fi

# Ask git whether this is a release cut, rather than inferring it from the
# version string.
#
# The previous rule was "a clean vX.Y.Z means we are on a tag; a +suffix means a
# dev cut". That is false: the suffix marks a DIRTY TREE or distance from a tag,
# not the absence of one. A clean checkout of a branch produces a bare vX.Y.Z
# too, so every CI dispatch build demanded ON_TAG=1 and could never satisfy it —
# release.yml run 33295204036 died here at the last step of 23 with everything
# else green. The rule was derived from a dev cut that happened to be dirty and
# never tested against a clean one.
#
# --exact-match answers the actual question and is the same condition the
# ON_TAG stamp records, so the gate and the build agree by construction.
GATE_ARGS=(--version "$VERSION")
if git -C "$PS3_TOOLCHAIN_ROOT" describe --exact-match --tags HEAD >/dev/null 2>&1; then
    say "On tag $(git -C "$PS3_TOOLCHAIN_ROOT" describe --exact-match --tags HEAD) — gating with --require-on-tag"
    GATE_ARGS+=(--require-on-tag)
else
    say "Not on a tag ($VERSION) — gating without --require-on-tag"
fi

say "Gating staged tree with check-release-tree.sh"
# Invoked through bash rather than executed directly: the exec bit does not
# survive every clone (a Windows checkout does not set it), and a release must
# not fail — or worse, be skipped — because of a file mode.
PS3_NM="$GATE_NM" bash "$script_dir/check-release-tree.sh" "$STAGE_DIR" "${GATE_ARGS[@]}" \
    || die "staged release tree failed check-release-tree.sh — see the FAIL lines above"

say "=== Done ==="
ls -lh "$ZIP_PATH" "$ZIP_PATH.sha256"
say "Stage tree: $STAGE_DIR"
say "Archive:    $ZIP_PATH"
