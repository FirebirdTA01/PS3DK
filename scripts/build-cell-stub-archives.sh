#!/usr/bin/env bash
# PS3 Custom Toolchain - stub-only the platform ABI libraries
#
# Builds self-contained `lib<name>_stub.a` archives for libraries that have no
# PSL1GHT runtime backing (i.e. cell/* headers ship as declaration-only and
# need a stub archive to satisfy the link).  Drives `nidgen archive` for each
# YAML in $STUB_YAMLS, then installs the resulting archive under
# $PS3DK/ppu/lib/ so samples can link with `-l<archive_name>_stub`.
#
# Canonical file names follow the Cell OS convention (lib*_stub.a).
# For Class 3 libraries (gcm_sys, io) that combine nidgen SPRX trampolines
# with PSL1GHT-name forwarders, the combined archive is installed under the
# Cell OS _stub name; a symlink aliases the PSL1GHT legacy name back
# to it.  -L$(PS3DK)/ppu/lib ordering ensures the symlink shadows any
# original PSL1GHT copy.  Reference Makefiles get the _stub name directly;
# PSL1GHT-style homebrew follows the symlink transparently.
#
# Add a YAML to $STUB_YAMLS as new zero-coverage libraries land
# (libsysutil_ap, libsysutil_imejp, libsysutil_subdisplay, libsysutil_music*,
# etc.).
#
# Usage:
#   source ./scripts/env.sh
#   ./scripts/build-cell-stub-archives.sh

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck disable=SC1091
source "$script_dir/env.sh"

say() { printf "[stub-archives] %s\n" "$*"; }
die() { printf "[stub-archives] ERROR: %s\n" "$*" >&2; exit 1; }
# shellcheck disable=SC1091
source "$script_dir/lib/stub-archive-helpers.sh"

# install_with_legacy <stub> <alias> <legacy dir> <object>... -- replace a
# PSL1GHT library. The PSL1GHT names that were import trampolines are nidgen
# aliases in the stub YAML; the ones that were C come from sdk/<legacy dir>,
# built for this ABI and appended to the stub archive. The archive keeps the
# canonical <stub>.a name and <alias>.a links to it.
install_with_legacy() {
    local stub="$1" alias="$2" legacy="$3"; shift 3
    local legacy_dir="$PS3_TOOLCHAIN_ROOT/sdk/$legacy" obj objs=()
    say "building legacy-name wrappers ($legacy, $abi)"
    PS3DEV="$PS3DEV" PS3DK="$PS3DK" PSL1GHT="$PS3DK" \
        PS3_TOOLCHAIN_ROOT="$PS3_TOOLCHAIN_ROOT" ABI_CFLAGS="$cc_flags" \
        make_clean_all "$legacy_dir"
    for obj in "$@"; do
        obj="$legacy_dir/build/$obj"
        [[ -f "$obj" ]] || die "legacy wrappers object missing after build: $obj"
        objs+=("$obj")
    done

    local target="$install_dir/$stub.a"
    install -m 0644 "${produced[0]}" "$target"
    "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" r "$target" "${objs[@]}" 2>/dev/null
    "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ranlib" "$target"
    ln -sf "$stub.a" "$install_dir/$alias.a"
    say "installed $stub.a + $alias.a symlink -> $install_dir/ (replaces PSL1GHT's)"
}

[[ -x "$PS3DEV/ppu/bin/powerpc64-ps3-elf-as" ]] \
    || die "PPU toolchain not installed. Run scripts/build-ppu-toolchain.sh first."
[[ -d "$PS3DK/ppu/lib" ]] \
    || die "PSL1GHT runtime not installed at \$PS3DK/ppu/lib. Run scripts/build-psl1ght.sh first."

NIDGEN_BIN="$(nidgen_bin "$PS3_TOOLCHAIN_ROOT")"  # honours CARGO_TARGET_DIR, as cargo does
say "building nidgen (release)"
bash "$PS3_TOOLCHAIN_ROOT/scripts/check-rust-version.sh"
cargo build --locked --release --manifest-path "$PS3_TOOLCHAIN_ROOT/tools/nidgen/Cargo.toml"
[[ -x "$NIDGEN_BIN" ]] || die "release nidgen missing after cargo build: $NIDGEN_BIN"

# Stub-archive YAMLs.  One entry per zero-PSL1GHT-coverage library.
STUB_YAMLS=(
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_screenshot_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_ap_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysmodule_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libnetctl_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libnet_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libssl_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libhttp_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libhttp_util_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_util_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_trophy_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_sns_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_clans_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_commerce2_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np_tus_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_np2_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libl10n_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_subdisplay_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_music_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_music_decode_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_music_export_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_imejp_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libgcm_sys_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libaudio_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libvoice_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libmic_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_avc2_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libcamera_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libresc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libovis_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libpngdec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libio_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libjpgdec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libspurs_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libspurs_jq_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_audio_out_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/librtc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsync_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsync2_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/librudp_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsheap_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_savedata_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_savedata_extra_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_avconf_ext_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libfont_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libfontFT_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libkey2char_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_userinfo_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_bgdl_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_game_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_game_exec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/liblv2_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/liblv2dbg_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libfiber_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libusbd_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libdmux_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_oskdialog_ext_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_search_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libcrashdump_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libpamf_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libadec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libvpost_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libatrac3plus_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libatrac3multi_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libcelpenc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libcelp8enc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsail_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsail_rec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libpngenc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libjpgenc_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libgifdec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libgem_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libvdec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libdaisy_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libdbg_libio_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libfreetype_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libfreetypeTT_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libgcm_gpad_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libmedi_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libprof_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libspudll_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_cross_controller_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_licensearea_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_photo_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_photo_decode_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_photo_export_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_photo_import_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_print_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_rec_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_remoteplay_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_sysconf_ext_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_video_export_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libsysutil_video_upload_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/extracted/libusbpspcm_stub.yaml"
    "$PS3_TOOLCHAIN_ROOT/tools/nidgen/nids/cellFs.yaml"
)

# Archives that earlier releases installed under a name the platform ABI
# does not use.  The archive now carries the system name; the old name
# stays as an alias so existing Makefiles keep linking.
declare -A PREVIOUS_ARCHIVE_NAME=(
    [libcrashdump_stub]=libsys_crashdump_stub.a
    [libkey2char_stub]=libcellKey2char_stub.a
    [libsysutil_game_stub]=libcellGame_stub.a
    [libsysutil_game_exec_stub]=libcellGameExec_stub.a
)

# PSL1GHT libraries that were pure import wrappers (one sprx.o of
# trampolines, no C code) are replaced by the nidgen archive: the
# PSL1GHT names are nidgen aliases (matched by FNID) of the system
# exports, and the PSL1GHT archive name is installed as an alias of the
# _stub archive, as libusb.a already is.
declare -A PSL1GHT_IMPORT_ALIAS=(
    [libaudio_stub]=libaudio.a
    [libcamera_stub]=libcamera.a
    [libgem_stub]=libgem.a
    [libhttp_util_stub]=libhttputil.a
    [liblv2dbg_stub]=liblv2dbg.a
    [libnetctl_stub]=libnetctl.a
    [libssl_stub]=libssl.a
    [libsysmodule_stub]=libsysmodule.a
    [libvdec_stub]=libvdec.a
    [libresc_stub]=libresc.a
    [cellFs]=libsysfs.a
    [libhttp_stub]=libhttp.a
)

OUT_ROOT="$PS3_TOOLCHAIN_ROOT/build/stub-archives"
# After the PSL1GHT->PS3DK install consolidation both targets resolve to
# the same directory, but the script still installs to both names so any
# downstream Makefile referring to either still works.
INSTALL_LIB_DEFAULT="$PS3DK/ppu/lib"
INSTALL_LIB_PS3DK="$PS3DK/ppu/lib"

mkdir -p "$OUT_ROOT" "$INSTALL_LIB_DEFAULT" "$INSTALL_LIB_PS3DK" "$INSTALL_LIB_PS3DK/lp64"

# Build stub archives for both ILP32 (default) and LP64 (-mlp64) multilib.
# LP64 archives go under $PS3DK/ppu/lib/lp64/ so GCC's multilib search
# picks them up automatically when linking with -mlp64.
for abi in ilp32 lp64; do
    case $abi in
        ilp32)
            install_dir="$INSTALL_LIB_PS3DK"
            out_subdir="$OUT_ROOT/$abi"
            abi_flag=""
            cc_flags=""
            ;;
        lp64)
            install_dir="$INSTALL_LIB_PS3DK/lp64"
            out_subdir="$OUT_ROOT/$abi"
            abi_flag="--abi lp64"
            cc_flags="-mlp64"
            ;;
    esac
    mkdir -p "$out_subdir" "$install_dir"

for yaml in "${STUB_YAMLS[@]}"; do
    [[ -f "$yaml" ]] || die "missing YAML: $yaml"
    name="$(basename "$yaml" .yaml)"
    out_dir="$OUT_ROOT/$name"
    mkdir -p "$out_dir"

    say "building $name ($abi)"
    # Start from an empty directory: an archive left by an earlier build
    # under a different name (archive_name changed) would make the glob
    # below find two.
    rm -rf "${out_subdir:?}/$name"
    "$NIDGEN_BIN" archive \
        --input "$yaml" \
        --toolchain-bin "$PS3DEV/ppu/bin" \
        --out-dir "$out_subdir/$name" \
        $abi_flag

    # Find the produced archive (basename comes from the YAML's archive_name
    # or library field - easier to glob than to re-derive).
    shopt -s nullglob
    produced=( "$out_subdir/$name"/lib*_stub.a )
    shopt -u nullglob
    [[ ${#produced[@]} -eq 1 ]] \
        || die "expected exactly one archive in $out_subdir/$name, got ${#produced[@]}"

    # libgcm_sys_stub.a: installed under the canonical Cell OS
    # name libgcm_sys_stub.a, with a libgcm_sys.a symlink aliasing back
    # for PSL1GHT compatibility.  -L$(PS3DK)/ppu/lib ordering ensures the
    # symlink shadows any original PSL1GHT copy; reference Makefiles get
    # the _stub name directly.
    #
    # The combined archive folds in sdk/libgcm_sys_legacy/ wrappers so it
    # resolves both cellGcm* names (nidgen) and PSL1GHT gcm* names
    # that <cell/gcm.h>'s static-inline forwarders still emit - until the
    # the platform ABI-primary surface reaches everywhere and those forwarders go
    # away.
    if [[ "$name" == "libnet_stub" ]]; then
        bash "$script_dir/build-libnet-archive.sh" "${produced[0]}" "$install_dir/libnet_stub.a" "$abi"
        ln -sf libnet_stub.a "$install_dir/libnet.a"
        say "installed SDK-owned libnet_stub.a + libnet.a ($abi)"
    elif [[ "$name" == "libgcm_sys_stub" ]]; then
        legacy_dir="$PS3_TOOLCHAIN_ROOT/sdk/libgcm_sys_legacy"
        say "building legacy-name wrappers (libgcm_sys_legacy, $abi)"
        PS3DEV="$PS3DEV" PS3DK="$PS3DK" ABI_CFLAGS="$cc_flags" \
            make_clean_all "$legacy_dir"
        legacy_obj="$legacy_dir/build/gcm_legacy_wrappers.o"
        [[ -f "$legacy_obj" ]] \
            || die "legacy wrappers object missing after build: $legacy_obj"

        target="$install_dir/libgcm_sys_stub.a"
        install -m 0644 "${produced[0]}" "$target"
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" r "$target" "$legacy_obj" 2>/dev/null
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ranlib" "$target"
        ln -sf libgcm_sys_stub.a "$install_dir/libgcm_sys.a"
        say "installed libgcm_sys_stub.a + libgcm_sys.a symlink -> $install_dir/"
    elif [[ "$name" == "libio_stub" ]]; then
        legacy_dir="$PS3_TOOLCHAIN_ROOT/sdk/libio_legacy"
        say "building legacy-name wrappers (libio_legacy, $abi)"
        PS3DEV="$PS3DEV" PS3DK="$PS3DK" ABI_CFLAGS="$cc_flags" \
            make_clean_all "$legacy_dir"
        legacy_obj="$legacy_dir/build/io_legacy_wrappers.o"
        [[ -f "$legacy_obj" ]] \
            || die "legacy wrappers object missing after build: $legacy_obj"

        target="$install_dir/libio_stub.a"
        install -m 0644 "${produced[0]}" "$target"
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" r "$target" "$legacy_obj" 2>/dev/null
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ranlib" "$target"
        ln -sf libio_stub.a "$install_dir/libio.a"
        say "installed libio_stub.a + libio.a symlink -> $install_dir/"
    elif [[ "$name" == "libc_stub" ]]; then
        extras_dir="$PS3_TOOLCHAIN_ROOT/sdk/libc_stub_extras"
        say "building libc_stub_extras (real spu_printf_*, $abi)"
        PS3DEV="$PS3DEV" PS3DK="$PS3DK" PSL1GHT="$PS3DK" ABI_CFLAGS="$cc_flags" \
            make_clean_all "$extras_dir"
        for extras_obj in "$extras_dir/build/"*.o; do
            [[ -f "$extras_obj" ]] || continue
            "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" r "${produced[0]}" \
                "$extras_obj" 2>/dev/null
        done
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ranlib" "${produced[0]}"
        # fsync, opendir and others must come from the toolchain's C library,
        # also when -lc_stub stands before it: the firmware's C library is
        # not loaded when a program starts.
        c_libraries=()
        for c_lib in libc.a libsysbase.a librt.a libm.a; do
            c_libraries+=( "$("$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc" ${cc_flags:+"$cc_flags"} -print-file-name="$c_lib")" )
        done
        hidden="$(NM="$PS3DEV/ppu/bin/powerpc64-ps3-elf-nm" OBJCOPY="$PS3DEV/ppu/bin/powerpc64-ps3-elf-objcopy" \
            bash "$PS3_TOOLCHAIN_ROOT/scripts/stub-hide-c-names.sh" "${produced[0]}" "${c_libraries[@]}")" \
            || die "libc_stub.a ($abi): cannot hide the names of the C library"
        say "libc_stub.a leaves to the C library: $(tr '\n' ' ' <<< "$hidden")"
        install -m 0644 "${produced[0]}" "$install_dir/"
        say "installed libc_stub.a -> $install_dir/ (nidgen + extras)"
    elif [[ "$name" == "libfiber_stub" ]]; then
        extras_dir="$PS3_TOOLCHAIN_ROOT/sdk/libfiber_stub_extras"
        say "building libfiber_stub_extras (pub init + TLS area, $abi)"
        PS3DEV="$PS3DEV" PS3DK="$PS3DK" PSL1GHT="$PS3DK" \
            PS3_TOOLCHAIN_ROOT="$PS3_TOOLCHAIN_ROOT" ABI_CFLAGS="$cc_flags" \
            make_clean_all "$extras_dir"
        for extras_obj in "$extras_dir/build/"*.o; do
            [[ -f "$extras_obj" ]] || continue
            "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" r "${produced[0]}" \
                "$extras_obj" 2>/dev/null
        done
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ranlib" "${produced[0]}"
        install -m 0644 "${produced[0]}" "$install_dir/"
        say "installed libfiber_stub.a -> $install_dir/ (nidgen + extras)"
    elif [[ "$name" == "libspurs_stub" ]]; then
        install_with_legacy libspurs_stub libspurs libspurs_legacy spurs_legacy.o
    elif [[ "$name" == "libfont_stub" ]]; then
        install_with_legacy libfont_stub libfont libfont_legacy \
            font_revision.o font_legacy.o
        # Earlier releases named this archive libcellFont_stub.a.
        ln -sf libfont_stub.a "$install_dir/libcellFont_stub.a"
    elif [[ "$name" == "libfontFT_stub" ]]; then
        install_with_legacy libfontFT_stub libfontFT libfontFT_legacy \
            fontft_revision.o fontft_legacy.o
        # Earlier releases named this archive libcellFontFT_stub.a.
        ln -sf libfontFT_stub.a "$install_dir/libcellFontFT_stub.a"
    elif [[ "$name" == "libjpgdec_stub" ]]; then
        install_with_legacy libjpgdec_stub libjpgdec libjpgdec_legacy \
            jpgdec_legacy.o
    elif [[ "$name" == "libpngdec_stub" ]]; then
        install_with_legacy libpngdec_stub libpngdec libpngdec_legacy \
            pngdec_legacy.o
    elif [[ "$name" == "libusbd_stub" ]]; then
        legacy_dir="$PS3_TOOLCHAIN_ROOT/sdk/libusb_legacy"
        say "building legacy-name wrappers (libusb_legacy, $abi)"
        PS3DEV="$PS3DEV" PS3DK="$PS3DK" PSL1GHT="$PS3DK" \
            PS3_TOOLCHAIN_ROOT="$PS3_TOOLCHAIN_ROOT" ABI_CFLAGS="$cc_flags" \
            make_clean_all "$legacy_dir"
        legacy_obj="$legacy_dir/build/usb_legacy_wrappers.o"
        [[ -f "$legacy_obj" ]] \
            || die "legacy wrappers object missing after build: $legacy_obj"

        target="$install_dir/libusbd_stub.a"
        install -m 0644 "${produced[0]}" "$target"
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ar" r "$target" "$legacy_obj" 2>/dev/null
        "$PS3DEV/ppu/bin/powerpc64-ps3-elf-ranlib" "$target"
        ln -sf libusbd_stub.a "$install_dir/libusb.a"
        say "installed libusbd_stub.a + libusb.a symlink -> $install_dir/"
    else
        install -m 0644 "${produced[0]}" "$install_dir/"
        say "installed $(basename "${produced[0]}") -> $install_dir/"
        psl1ght_name="${PSL1GHT_IMPORT_ALIAS[$name]:-}"
        if [[ -n "$psl1ght_name" ]]; then
            ln -sf "$(basename "${produced[0]}")" "$install_dir/$psl1ght_name"
            say "installed $psl1ght_name symlink -> $(basename "${produced[0]}") (replaces PSL1GHT's)"
        fi
        previous_name="${PREVIOUS_ARCHIVE_NAME[$name]:-}"
        if [[ -n "$previous_name" ]]; then
            ln -sf "$(basename "${produced[0]}")" "$install_dir/$previous_name"
            say "installed $previous_name symlink -> $(basename "${produced[0]}") (earlier releases' name)"
        fi
    fi
done

# The platform ABI links its C maths and C++ runtimes from PRX modules
# (sys_libm, sys_libstdcxx) through libm_stub.a and libstdc++_stub.a.  Ours are
# the toolchain's static newlib libm and GCC libstdc++, so no import
# trampolines are generated for either: sys_libstdcxx is a different C++
# library whose std::string members share mangled names with GCC's old-ABI
# ones, and binding those names to it would corrupt memory silently.  The two
# link names still resolve, so a reference Makefile's -lm_stub -lstdc++_stub
# links: libm_stub.a is a linker script pulling in the toolchain libm of the
# same ABI plus our libm_sysnames addon (the system libm's remaining export
# names, which newlib libm does not provide), and libstdc++_stub.a is an
# empty archive because g++ already links libstdc++.
printf '/* Reference link name for the C maths library: the toolchain libm plus our libm_sysnames addon (system-libm export names newlib does not provide). */\nGROUP(-lm_sysnames -lm)\n' \
    > "$install_dir/libm_stub.a"
# libm_stub.a's GROUP(-lm_sysnames -lm) must resolve even in a stub-only
# install where the SDK libraries (and so the real libm_sysnames.a) have
# never been built: install an EMPTY placeholder archive when none is present,
# exactly like libstdc++_stub.a.  Never overwrite an existing one, so the real
# archive from build-sdk.sh survives a later stub rerun.
if [[ ! -e "$install_dir/libm_sysnames.a" ]]; then
    printf '!<arch>\n' > "$install_dir/libm_sysnames.a"
    say "installed empty placeholder libm_sysnames.a (no SDK libraries built yet) -> $install_dir/"
fi
printf '!<arch>\n' > "$install_dir/libstdc++_stub.a"
say "installed libm_stub.a (GROUP(-lm_sysnames -lm)) + empty libstdc++_stub.a -> $install_dir/"

done   # close outer abi loop

say "verifying every reference stub archive name is installed"
PS3DK="$PS3DK" PS3DEV="$PS3DEV" \
    bash "$PS3_TOOLCHAIN_ROOT/tests/sdk/reference-stub-archive-names-test.sh" \
    || die "installed archives failed tests/sdk/reference-stub-archive-names-test.sh"
