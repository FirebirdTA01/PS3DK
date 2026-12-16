#!/usr/bin/env bash
# PS3 Custom Toolchain - build and install Linux host tools.
#
# Installs repo-owned host tools into $PS3DEV/bin and mirrors them into
# $PS3DK/bin so CMake find_program() consumers can use the staged tools
# without in-tree fallback paths.

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck disable=SC1091
source "$script_dir/env.sh"

say() { printf "[host-tools] %s\n" "$*"; }
die() { printf "[host-tools] ERROR: %s\n" "$*" >&2; exit 1; }

usage() {
    cat <<'EOF'
Usage: scripts/install-host-tools.sh

Builds and installs Linux host tools into $PS3DEV/bin, with a mirror
under $PS3DK/bin.
EOF
}

for arg in "$@"; do
    case "$arg" in
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $arg" ;;
    esac
done

TOOLS_DIR="$PS3_TOOLCHAIN_ROOT/tools"
INSTALL_BINS=("$PS3DEV/bin" "$PS3DK/bin")

JOBS="${JOBS:-}"
if [[ -z "$JOBS" ]]; then
    if command -v nproc >/dev/null 2>&1; then
        JOBS="$(nproc)"
    else
        JOBS=4
    fi
fi

install_tool() {
    local src="$1"
    local name="$2"

    [[ -x "$src" ]] || die "host tool missing or not executable: $src"
    for dir in "${INSTALL_BINS[@]}"; do
        install -d "$dir"
        install -m 0755 "$src" "$dir/$name"
        say "installed $name -> $dir/$name"
    done
}

build_rust_workspace() {
    say "building Rust workspace (release)"
    bash "$PS3_TOOLCHAIN_ROOT/scripts/check-rust-version.sh"
    cargo build --locked --release --workspace --manifest-path "$TOOLS_DIR/Cargo.toml"

    local out="$TOOLS_DIR/target/release"
    local bin
    # Every workspace [[bin]], derived rather than listed.  This was a
    # hardcoded list of four when the workspace built seven, so a from-source
    # install silently lacked prx-gen and the SFO tools that the Windows
    # release ships, and the gap only surfaced at the first ps3_add_prx or
    # ps3_add_pkg.  scripts/list-rust-bins.sh is the one place the names live
    # now; adding a [[bin]] to tools/Cargo.toml is enough.
    #
    # Two-sided, and the order matters: assert the build produced every
    # derived binary FIRST, so a [[bin]] cargo did not emit is reported as
    # "a workspace binary is not being shipped" naming all of them, rather
    # than as install_tool's per-file "host tool missing or not executable"
    # on whichever one the loop happened to reach first.
    "$script_dir/list-rust-bins.sh" --check "$out"

    while read -r bin; do
        install_tool "$out/$bin" "$bin"
    done < <("$script_dir/list-rust-bins.sh")

    # gcc -mprx runs prx-gen as its linker and looks beside ld first, then on
    # PATH.  The link makes it work without PATH.
    install -d "$PS3DEV/ppu/powerpc64-ps3-elf/bin"
    ln -sfn ../../../bin/prx-gen "$PS3DEV/ppu/powerpc64-ps3-elf/bin/prx-gen"
}

build_rsx_cg_compiler() {
    say "building rsx-cg-compiler"
    local src="$TOOLS_DIR/rsx-cg-compiler"
    local build="$PS3_BUILD_ROOT/host-tools-linux/rsx-cg-compiler"

    cmake -S "$src" -B "$build" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$build" --target rsx-cg-compiler rsxcg2elf -j "$JOBS"

    install_tool "$build/rsx-cg-compiler" "rsx-cg-compiler"
    install_tool "$build/rsxcg2elf" "rsxcg2elf"
    # cgnv2elf: compatibility name for existing Makefiles, a relative
    # symlink to rsxcg2elf in each bin directory.
    local dir
    for dir in "${INSTALL_BINS[@]}"; do
        ln -sfn rsxcg2elf "$dir/cgnv2elf"
        say "linked cgnv2elf -> rsxcg2elf in $dir"
    done
}

build_sprx_linker() {
    say "building sprxlinker"
    make -C "$TOOLS_DIR/sprx-linker" install PS3DEV="$PS3DEV" PS3DK="$PS3DK"
}

build_pkg() {
    local build="$PS3_BUILD_ROOT/host-tools-linux/sfo-pkg"
    bash "$script_dir/build-pkg-host.sh" "$build"
    install_tool "$build/pkg" "pkg"
}

build_psgl_shader_builder() {
    say "building psgl-shader-builder"
    local src="$TOOLS_DIR/psgl-shader-builder/psgl_shader_builder.c"
    local ffp_src="$PS3_TOOLCHAIN_ROOT/sdk/libPSGL/src/ffp_emit.c"
    local ffp_inc="$PS3_TOOLCHAIN_ROOT/sdk/libPSGL/src"
    local build="$PS3_BUILD_ROOT/host-tools-linux/psgl-shader-builder"

    mkdir -p "$build"
    local ver_file="$PS3_TOOLCHAIN_ROOT/tools/VERSION"
    [[ -f "$ver_file" ]] || die "tools/VERSION missing: $ver_file"
    local ver
    ver="$(tr -d ' \t\r\n' < "$ver_file")"
    [[ -n "$ver" ]] || die "tools/VERSION is empty: $ver_file"

    gcc -std=c11 -O2 -Wall -DPSGL_SHADER_BUILDER_VERSION="\"$ver\"" \
        -I"$ffp_inc" "$src" "$ffp_src" -o "$build/psgl-shader-builder"
    install_tool "$build/psgl-shader-builder" "psgl-shader-builder"
}

[[ -d "$PS3DEV" ]] || die "PS3DEV does not exist: $PS3DEV (run scripts/bootstrap.sh first)"
[[ -d "$PS3DK" ]] || install -d "$PS3DK"

build_rust_workspace
build_rsx_cg_compiler
build_sprx_linker
build_pkg
build_psgl_shader_builder

say "done"
