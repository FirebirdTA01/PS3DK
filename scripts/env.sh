#!/usr/bin/env bash
# PS3 Custom Toolchain — environment
#
# Source this file to activate the toolchain:
#   source ./scripts/env.sh
#
# Exports:
#   PS3_TOOLCHAIN_ROOT   repo root (absolute)
#   PS3DEV               install prefix ($PS3_TOOLCHAIN_ROOT/stage/ps3dev)
#   PPU_PREFIX           $PS3DEV/ppu          (newlib sysroot for PPU)
#   SPU_PREFIX           $PS3DEV/spu          (newlib sysroot for SPU)
#   PS3DK                $PS3DEV/ps3dk        (unified runtime + SDK install
#                                               root — libsysbase, libc, librt,
#                                               liblv2, libgcm_cmd, libdbgfont,
#                                               cell/* + sys/* headers, and the
#                                               ppu_rules / spu_rules / base_rules
#                                               Makefile fragments all land here.
#                                               Read by the PPU GCC driver via
#                                               getenv() in LIB_LV2_SPEC.)
#   PSL1GHT              $PS3DK               (back-compat alias for sample
#                                               Makefiles that still include
#                                               $(PSL1GHT)/ppu_rules; same path
#                                               as PS3DK now that build-psl1ght.sh
#                                               installs into the unified tree)
#   PS3_BUILD_ROOT       short path used for intermediate builds to avoid MAX_PATH
#   SOURCE_DATE_EPOCH    commit time of the checkout, unless already set
#
# Adds $PS3DEV/bin, $PPU_PREFIX/bin, and $SPU_PREFIX/bin to PATH.

# Resolve the repo root from this script's location.
_env_self="${BASH_SOURCE[0]}"
if [[ -z "$_env_self" ]]; then
    echo "env.sh must be sourced from bash, not executed directly." >&2
    return 1 2>/dev/null || exit 1
fi
_env_dir="$(cd "$(dirname "$_env_self")" && pwd -P)"
export PS3_TOOLCHAIN_ROOT="$(cd "$_env_dir/.." && pwd -P)"

export PS3DEV="${PS3DEV:-$PS3_TOOLCHAIN_ROOT/stage/ps3dev}"
export PPU_PREFIX="$PS3DEV/ppu"
export SPU_PREFIX="$PS3DEV/spu"
export PS3DK="$PS3DEV/ps3dk"
# PSL1GHT is now a back-compat alias for PS3DK — sample Makefiles
# include $(PSL1GHT)/ppu_rules, and build-psl1ght.sh installs the
# runtime + Makefile rules into PS3DK.
export PSL1GHT="$PS3DK"

# Default pkg icon for every sample that doesn't set ICON0 itself.
# PSL1GHT's ppu_rules does `ICON0 ?= $(PS3DEV)/bin/ICON0.PNG` - exporting
# ICON0 here wins the ?= and makes the pkg pipeline read directly from
# sdk/assets/ instead of the staged copy.  Editing sdk/assets/ICON0.PNG
# then immediately propagates to every sample's next `make pkg`, no
# build-sdk.sh step required.
export ICON0="$PS3_TOOLCHAIN_ROOT/sdk/assets/ICON0.PNG"

# Short build root avoids MAX_PATH blow-ups when GCC nests autotools output.
# Override in your shell if C:/ps3tc is unsuitable.
export PS3_BUILD_ROOT="${PS3_BUILD_ROOT:-$HOME/ps3tc/build}"

# Build timestamps come from the checked-out commit, not the clock, so two
# builds of one commit embed the same date: pod2man dates the binutils man
# pages from it, GCC's __DATE__/__TIME__ and rsx-cg-compiler's follow it.
# A value already in the environment wins; outside a git checkout it stays
# unset and the tools fall back to the current time.
if [[ -z "${SOURCE_DATE_EPOCH:-}" ]]; then
    # The || keeps a failed query (no git, not a checkout) from aborting a
    # caller that sources this file under set -e.
    _env_sde="$(git -C "$PS3_TOOLCHAIN_ROOT" log -1 --format=%ct 2>/dev/null)" || _env_sde=""
    if [[ -n "$_env_sde" ]]; then
        export SOURCE_DATE_EPOCH="$_env_sde"
    fi
    unset _env_sde
fi

# macOS: the scripts need bash 4 or newer, and the build needs Homebrew's GNU
# make, patch, bison, flex and libtool ahead of the older copies in /usr/bin
# (the BSD patch there cannot apply git renames).  Those Homebrew directories
# go first on PATH; nothing changes on other hosts.
if [[ "$(uname -s)" == Darwin ]]; then
    _env_hb="${HOMEBREW_PREFIX:-}"
    if [[ -z "$_env_hb" ]]; then
        for _env_hb in /opt/homebrew /usr/local ""; do
            [[ -x "$_env_hb/bin/brew" ]] && break
        done
    fi
    if [[ -n "$_env_hb" ]]; then
        _env_front=""
        _env_rest=":$PATH:"
        for _p in "$_env_hb/opt/bison/bin" "$_env_hb/opt/flex/bin" \
                  "$_env_hb/opt/make/libexec/gnubin" "$_env_hb/opt/gpatch/libexec/gnubin" \
                  "$_env_hb/opt/libtool/libexec/gnubin" "$_env_hb/bin"; do
            [[ -d "$_p" ]] || continue
            _env_front="$_env_front$_p:"
            _env_rest="${_env_rest//:$_p:/:}"
        done
        _env_rest="${_env_rest#:}"
        export PATH="$_env_front${_env_rest%:}"
        unset _env_front _env_rest _p
    fi
    unset _env_hb
    if (( BASH_VERSINFO[0] < 4 )); then
        echo "PS3DK scripts need bash 4 or newer; this is bash $BASH_VERSION." >&2
        echo "Install it with 'brew install bash' and run the scripts with Homebrew's bash." >&2
        # shellcheck disable=SC2317
        return 1 2>/dev/null || exit 1
    fi
fi

# Prepend toolchain bin dirs so powerpc64-ps3-elf-* / spu-elf-* / ppu-* /
# spu-* shadow any system copies.  Target-specific prefixes first (that's
# where GCC/binutils actually install), then the umbrella $PS3DEV/bin which
# is a future home for unified symlinks / PSL1GHT helpers.
for _p in "$PS3DEV/bin" "$PPU_PREFIX/bin" "$SPU_PREFIX/bin"; do
    case ":$PATH:" in
        *":$_p:"*) ;;
        *) export PATH="$_p:$PATH" ;;
    esac
done
unset _p

# MSYS2 safety net: if we're in MSYS2, make sure the mingw64 toolchain comes first
# (mingw's gcc is the host compiler used to build the cross toolchain).
if [[ "${MSYSTEM:-}" == "MINGW64" || "${MSYSTEM:-}" == "UCRT64" ]]; then
    case ":$PATH:" in
        *":/mingw64/bin:"*) ;;
        *) export PATH="/mingw64/bin:$PATH" ;;
    esac
fi

# ---------------------------------------------------------------------------
# ps3tc_replacing  (t_cab4a49d)
#
# Emit one greppable log line for an artifact that REPLACES a vendored PSL1GHT
# copy at install time.  Call it immediately after each `install` / `cp` / `ln`
# site that lands an SDK-built artifact over (or as an alias of) a path the
# vendored PSL1GHT would also provide, so a full build log greps to the
# complete list.
#
#   ps3tc_replacing <installed_rel_path> <source_desc>
#
#     <installed_rel_path>  path inside the install prefix, relative, e.g.
#                           "ppu/lib/librt.a" or "bin/sprxlinker".  The SAME
#                           string appears in scripts/installed-copy-map.tsv
#                           and docs/installed-copy-map.md.
#     <source_desc>         where OUR copy came from, e.g. "runtime/lv2/librt"
#                           or "libsysutil_stub.a (symlink)".
#
# Output (fixed, stable format -- grep for ^REPLACING):
#   REPLACING ppu/lib/librt.a with runtime/lv2/librt (vendored copy at ppu/lib/librt.a is NOT installed)
#
# The builder that emits each installed path is recorded in
# scripts/installed-copy-map.tsv and printed by scripts/which-copy.sh; it is
# intentionally NOT part of the log line (the card fixes the format).
#
# The three places an <installed_rel_path> must agree -- the per-site call,
# the TSV manifest, and the docs page -- are cross-checked by
# tests/sdk/installed-copy-map-consistency-test.sh.
# ---------------------------------------------------------------------------
ps3tc_replacing() {
    local installed="$1" src="$2"
    printf 'REPLACING %s with %s (vendored copy at %s is NOT installed)\n' "$installed" "$src" "$installed"
}

# Informational banner only when sourced interactively.
if [[ $- == *i* ]]; then
    echo "ps3 toolchain env loaded"
    echo "  PS3_TOOLCHAIN_ROOT = $PS3_TOOLCHAIN_ROOT"
    echo "  PS3DEV             = $PS3DEV"
    echo "  PS3_BUILD_ROOT     = $PS3_BUILD_ROOT"
fi
