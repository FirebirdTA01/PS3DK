#!/usr/bin/env bash
# PS3 Custom Toolchain — cross-compile Windows host tools.
#
# Cross-compiles the host-side tools the sample-build pipeline needs into
# x86_64-w64-mingw32 PE32+ binaries, plus the support libraries (zlib, GMP,
# OpenSSL) those tools link against.  Output stages under
# $PS3_TOOLCHAIN_ROOT/stage/host-tools-windows/bin/, ready to be merged into
# the Windows release zip by package-windows-release.sh.
#
# Tools cross-compiled here:
#   * Rust workspace      — nidgen.exe, abi-verify.exe, coverage-report.exe
#   * rsx-cg-compiler.exe — independent Cg→NV40 shader compiler (CMake)
#   * make_self.exe       — CEX-signed SELF builder (gmp + openssl + zlib)
#   * make_self_npdrm.exe — NPDRM-signed SELF builder (same libs)
#   * make_sprx.exe       — CEX-signed SPRX builder (same source, -DSPRX)
#   * package_finalize.exe — npdrm pkg finalisation (same libs)
#   * fself.exe           — fake-signed SELF builder (zlib only)
#   * bin2s.exe           — PSL1GHT binary-to-assembly helper
#   * cgcomp.exe          — legacy PSL1GHT Cg shader compiler
#   * psgl-shader-builder.exe — PSGL fixed-function shader library builder
#   * sprxlinker.exe      — post-link ELF fixups (libelf, vendored)
#
# Cached intermediates live under $PS3_BUILD_ROOT/host-tools-windows/.
# Re-runs are incremental: each lib has a stamp file and skips when present.
# Pass --clean to wipe the cache.
#
# Usage:
#   source ./scripts/env.sh
#   ./scripts/build-host-tools-windows.sh

set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck disable=SC1091
source "$script_dir/env.sh"

say()  { printf "[host-tools-win] %s\n" "$*"; }
warn() { printf "[host-tools-win] WARNING: %s\n" "$*" >&2; }
die()  { printf "[host-tools-win] ERROR: %s\n" "$*" >&2; exit 1; }

HOST_TRIPLE="x86_64-w64-mingw32"
JOBS="$(nproc 2>/dev/null || echo 4)"

# Cross-compile root: where mingw libraries land.  Kept under the build root
# (gitignored) so it survives across `git clean -fdx` of the source tree.
DEPS_ROOT="$PS3_BUILD_ROOT/host-tools-windows/deps-${HOST_TRIPLE}"
SRC_ROOT="$PS3_BUILD_ROOT/host-tools-windows/src"

# Final stage: where the .exe + .py + asset files for the Windows release land.
STAGE_ROOT="$PS3_TOOLCHAIN_ROOT/stage/host-tools-windows"
STAGE_BIN="$STAGE_ROOT/bin"

# Reproducible Windows host tools.
#   REPRO_LD : zero the PE TimeDateStamp in every shipped .exe/.dll via
#              --no-insert-timestamp, so builds are byte-identical run to run.
#   REPRO_CC : strip the CI build tree and the repo check-out path out of the
#              DWARF (__FILE__ / debug info) in the C/C++ host tools.
# The Rust host tools get their own equivalent RUSTFLAGS inline below.
REPRO_LD="-Wl,--no-insert-timestamp"
REPRO_CC="-ffile-prefix-map=$PS3_BUILD_ROOT=/ps3dk-build -ffile-prefix-map=$PS3_TOOLCHAIN_ROOT=."

CLEAN=0
for arg in "$@"; do
    case "$arg" in
        --clean) CLEAN=1 ;;
        --help|-h)
            sed -n '2,40p' "$0"
            exit 0
            ;;
        *) die "Unknown argument: $arg (use --help)" ;;
    esac
done

if [[ "$CLEAN" -eq 1 ]]; then
    say "Cleaning $DEPS_ROOT and $STAGE_ROOT"
    rm -rf "$DEPS_ROOT" "$STAGE_ROOT"
fi

mkdir -p "$DEPS_ROOT" "$SRC_ROOT" "$STAGE_BIN"

# Verify the cross compiler resolves before doing anything.
command -v "$HOST_TRIPLE-gcc" >/dev/null \
    || die "$HOST_TRIPLE-gcc not on PATH — install mingw-w64-gcc (see README 'Optional: cross-build the Windows-hosted toolchain release')"
say "Using $HOST_TRIPLE-gcc: $(command -v "$HOST_TRIPLE-gcc")"

# -----------------------------------------------------------------------------
# Source tarballs.  Pinned versions; each mirror's bytes are verified as it
# is fetched, so a mirror answering 200 with the wrong content falls through to
# the next one instead of poisoning the whole chain.
# -----------------------------------------------------------------------------
ZLIB_VER="1.3.1"
ZLIB_SHA256="9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
# Release-tagged URLs first: a tagged artifact does not move, while a project's
# top-level download page rotates old versions away as new ones ship - which is
# exactly what broke the v0.12.43 release build.
ZLIB_URLS=(
    "https://github.com/madler/zlib/releases/download/v${ZLIB_VER}/zlib-${ZLIB_VER}.tar.gz"
    "https://zlib.net/fossils/zlib-${ZLIB_VER}.tar.gz"
    "https://zlib.net/zlib-${ZLIB_VER}.tar.gz"
)

GMP_VER="6.3.0"
GMP_SHA256="a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898"
# The last three are mirrors of other operators: on 2026-12-17 gmplib.org and
# ftp.gnu.org did not answer at the same time, and a release build stopped.
GMP_URLS=(
    "https://gmplib.org/download/gmp/gmp-${GMP_VER}.tar.xz"
    "https://ftp.gnu.org/gnu/gmp/gmp-${GMP_VER}.tar.xz"
    "https://mirror.csclub.uwaterloo.ca/gnu/gmp/gmp-${GMP_VER}.tar.xz"
    "https://mirrors.ocf.berkeley.edu/gnu/gmp/gmp-${GMP_VER}.tar.xz"
    "https://ftp.fau.de/gnu/gmp/gmp-${GMP_VER}.tar.xz"
)

# OpenSSL 3.0.x is a long-term support line and the lowest-friction line to
# cross-compile to mingw — newer 3.x branches occasionally ship configure
# changes that break mingw cross-builds.  3.0.x receives security backports
# until 2026-09 per the OpenSSL release strategy.
OPENSSL_VER="3.0.16"
OPENSSL_SHA256="57e03c50feab5d31b152af2b764f10379aecd8ee92f16c985983ce4a99f7ef86"
OPENSSL_URLS=(
    "https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VER}/openssl-${OPENSSL_VER}.tar.gz"
    "https://www.openssl.org/source/openssl-${OPENSSL_VER}.tar.gz"
)

# Mike Riepe's libelf 0.8.13 — the last upstream release (2009).  Frozen
# API, ~3 KLOC, no zlib/zstd dep.  This is the same source the MSYS2
# mingw-w64-libelf package ships and the only libelf small enough to
# vendor cleanly into a cross-build pipeline.  mr511.de is dead; we pull
# from fossies.org with sources.openwrt.org as a fallback.
LIBELF_VER="0.8.13"
LIBELF_SHA256="591a9b4ec81c1f2042a97aa60564e0cb79d041c52faa7416acb38bc95bd2c76d"
LIBELF_URLS=(
    "https://fossies.org/linux/misc/old/libelf-${LIBELF_VER}.tar.gz"
    "https://sources.openwrt.org/libelf-${LIBELF_VER}.tar.gz"
)

# GNU make, shipped as bin/make.exe: the PSL1GHT-style Makefile path
# (ppu_rules and friends) needs a make, and neither Windows nor Git for
# Windows has one.
MAKE_VER="4.4.1"
MAKE_SHA256="dd16fb1d67bfab79a72f5e8390735c49e3e8e70b4945a15ab1f81ddb78658fb3"
MAKE_URLS=(
    "https://ftp.gnu.org/gnu/make/make-${MAKE_VER}.tar.gz"
    "https://ftpmirror.gnu.org/make/make-${MAKE_VER}.tar.gz"
    "https://mirror.csclub.uwaterloo.ca/gnu/make/make-${MAKE_VER}.tar.gz"
    "https://mirrors.ocf.berkeley.edu/gnu/make/make-${MAKE_VER}.tar.gz"
    "https://ftp.fau.de/gnu/make/make-${MAKE_VER}.tar.gz"
)

# -----------------------------------------------------------------------------
# Helpers
# -----------------------------------------------------------------------------

# Fetch with PER-URL verification.  A mirror that answers 200 with the wrong
# bytes is not a successful download: zlib.net rotated 1.3.1 off its top-level
# path (normal practice once a newer zlib ships) and served a 355-byte HTML
# page under the tarball's name.  wget reported success, this function
# returned, and the two mirrors behind it - both of which had the correct
# file - were never tried, because verification used to happen after the whole
# chain rather than inside it.  A wrong-content 200 could therefore poison a
# fetch that had two good sources available.
#
# So the hash is an argument now, and a mirror only counts as having worked if
# what it returned matches it.  Anything else moves to the next mirror.
fetch() {
    local tarball="$1" expected="$2"; shift 2
    local dest="$SRC_ROOT/$tarball"

    # An already-present file is verified too.  It used to be trusted on
    # existence alone, so a poisoned or truncated cache entry survived every
    # later run - and --continue below would happily resume onto it.
    if [[ -f "$dest" ]]; then
        if [[ "$(sha256sum "$dest" | awk '{print $1}')" == "$expected" ]]; then
            return 0
        fi
        say "Cached $tarball does not match its pin; discarding it"
        rm -f "$dest"
    fi

    for url in "$@"; do
        say "Fetching $url"
        if ! wget --quiet \
            --timeout=30 \
            --dns-timeout=15 \
            --connect-timeout=15 \
            --read-timeout=30 \
            --tries=3 \
            --waitretry=5 \
            -O "$dest" "$url"; then
            rm -f "$dest"
            continue
        fi
        local actual
        actual="$(sha256sum "$dest" | awk '{print $1}')"
        if [[ "$actual" == "$expected" ]]; then
            return 0
        fi
        say "  $url returned content that does not match the pin (got $actual); trying the next mirror"
        rm -f "$dest"
    done
    die "No mirror returned $tarball matching $expected"
}

verify_sha256() {
    local tarball="$1" expected="$2"
    local actual
    actual="$(sha256sum "$SRC_ROOT/$tarball" | awk '{print $1}')"
    [[ "$actual" == "$expected" ]] \
        || die "SHA256 mismatch for $tarball: expected $expected, got $actual"
}

extract_once() {
    local tarball="$1" dirname="$2"
    if [[ -d "$SRC_ROOT/$dirname" ]]; then
        return 0
    fi
    say "Extracting $tarball -> $SRC_ROOT/$dirname"
    tar -xf "$SRC_ROOT/$tarball" -C "$SRC_ROOT"
}

ensure_psl1ght_source() {
    local psl1ght_src="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT"
    # Probe the full set of sources every PSL1GHT-derived tool needs:
    # geohot/make_self.c + fself/source/ (build_psl1ght_tools), and
    # generic/bin2s.c + cgcomp/source (build_psl1ght_legacy_tools), and
    # tools/ps3py helpers we still stage (fself.py + Struct.py).
    # The checkout is moved to the pinned commit on every run, so a stale
    # or partial checkout cannot pass; the probe after it catches a layout change.
    if [[ -e "$psl1ght_src" && ! -d "$psl1ght_src/.git" ]]; then
        die "PSL1GHT source at $psl1ght_src is incomplete and is not a git checkout. Run scripts/bootstrap.sh or remove that directory and re-run."
    fi

    command -v git >/dev/null \
        || die "git not on PATH (needed to check out the pinned PSL1GHT). Run scripts/bootstrap.sh first."

    # The commit bootstrap.sh pins, never upstream's latest master: these
    # tools must come from the same source as the PSL1GHT runtime, and the
    # Linux tools tarball (build-psl1ght-host-tools-linux.sh) uses the pin too.
    local pin
    pin="$(sed -n 's/^PSL1GHT_COMMIT="\([0-9a-f]*\)".*/\1/p' "$script_dir/bootstrap.sh")"
    [[ ${#pin} -eq 40 ]] || die "could not read PSL1GHT_COMMIT from scripts/bootstrap.sh"
    mkdir -p "$(dirname "$psl1ght_src")"
    # Depth 1 at the pin: nothing reads the history.
    if [[ ! -d "$psl1ght_src/.git" ]]; then
        say "Fetching PSL1GHT source for host tools"
        mkdir -p "$psl1ght_src"
        git -C "$psl1ght_src" init -q
        git -C "$psl1ght_src" remote add origin https://github.com/ps3dev/PSL1GHT.git
    fi
    git -C "$psl1ght_src" checkout -q "$pin" 2>/dev/null \
        || { git -C "$psl1ght_src" fetch -q --depth 1 origin "$pin" && git -C "$psl1ght_src" checkout -q "$pin"; } \
        || die "cannot check out PSL1GHT $pin"

    [[ -f "$psl1ght_src/tools/generic/bin2s.c" \
    && -d "$psl1ght_src/tools/cgcomp/source" \
    && -f "$psl1ght_src/tools/geohot/make_self.c" \
    && -d "$psl1ght_src/tools/fself/source" \
    && -f "$psl1ght_src/tools/ps3py/fself.py" \
    && -f "$psl1ght_src/tools/ps3py/Struct.py" ]] \
        || die "PSL1GHT host-tool sources missing after fetch"
}

# -----------------------------------------------------------------------------
# 1. zlib (static, mingw)
# -----------------------------------------------------------------------------
build_zlib() {
    local stamp="$DEPS_ROOT/.zlib-${ZLIB_VER}-stamp"
    [[ -f "$stamp" ]] && { say "zlib already built"; return 0; }

    fetch "zlib-${ZLIB_VER}.tar.gz" "$ZLIB_SHA256" "${ZLIB_URLS[@]}"
    verify_sha256 "zlib-${ZLIB_VER}.tar.gz" "$ZLIB_SHA256"
    extract_once "zlib-${ZLIB_VER}.tar.gz" "zlib-${ZLIB_VER}"

    say "Building zlib for $HOST_TRIPLE"
    (cd "$SRC_ROOT/zlib-${ZLIB_VER}" && \
        CC="$HOST_TRIPLE-gcc" AR="$HOST_TRIPLE-ar" RANLIB="$HOST_TRIPLE-ranlib" \
        ./configure --prefix="$DEPS_ROOT" --static && \
        make -j"$JOBS" libz.a && \
        make install)
    touch "$stamp"
}

# -----------------------------------------------------------------------------
# 2. GMP (static, mingw)
# -----------------------------------------------------------------------------
build_gmp() {
    local stamp="$DEPS_ROOT/.gmp-${GMP_VER}-stamp"
    [[ -f "$stamp" ]] && { say "GMP already built"; return 0; }

    fetch "gmp-${GMP_VER}.tar.xz" "$GMP_SHA256" "${GMP_URLS[@]}"
    verify_sha256 "gmp-${GMP_VER}.tar.xz" "$GMP_SHA256"
    extract_once "gmp-${GMP_VER}.tar.xz" "gmp-${GMP_VER}"

    say "Building GMP for $HOST_TRIPLE"
    local obj="$PS3_BUILD_ROOT/host-tools-windows/build/gmp-${GMP_VER}"
    rm -rf "$obj"
    mkdir -p "$obj"
    local build_triple
    build_triple="$(uname -m)-pc-linux-gnu"
    # GMP 6.3.0's "long long reliability test 1" includes a K&R-style
    # function definition `void g(){}` then calls `g(...)` with multiple
    # arguments.  GCC 15 (default C2x) treats `()` as "no args" and rejects
    # the call.  Pinning to C99 makes `()` mean "unspecified args" again,
    # which is what the test was written for.  -fpermissive is unnecessary
    # under the C99 dialect — the offending semantics simply don't apply.
    (cd "$obj" && \
        "$SRC_ROOT/gmp-${GMP_VER}/configure" \
            --prefix="$DEPS_ROOT" \
            --build="$build_triple" \
            --host="$HOST_TRIPLE" \
            --disable-shared \
            --enable-static \
            --disable-assembly \
            CC="$HOST_TRIPLE-gcc -std=gnu99" \
            CC_FOR_BUILD="gcc -std=gnu99" && \
        make -j"$JOBS" && \
        make install)
    touch "$stamp"
}

# -----------------------------------------------------------------------------
# 3. OpenSSL (static, mingw — only need libcrypto for our tools)
# -----------------------------------------------------------------------------
build_openssl() {
    local stamp="$DEPS_ROOT/.openssl-${OPENSSL_VER}-fresh-neutral-dirs-stamp"
    [[ -f "$stamp" ]] && { say "OpenSSL already built"; return 0; }

    fetch "openssl-${OPENSSL_VER}.tar.gz" "$OPENSSL_SHA256" "${OPENSSL_URLS[@]}"
    verify_sha256 "openssl-${OPENSSL_VER}.tar.gz" "$OPENSSL_SHA256"
    # Always from a fresh tree: a tree kept from an earlier configure (the CI
    # deps cache restores one) keeps objects whose compiled-in directories
    # make does not see change, and those are what the tools link.
    rm -rf -- "${SRC_ROOT:?}/openssl-${OPENSSL_VER}"
    extract_once "openssl-${OPENSSL_VER}.tar.gz" "openssl-${OPENSSL_VER}"

    say "Building OpenSSL for $HOST_TRIPLE"
    # 3.0.x doesn't accept no-docs / no-apps / no-stdio (those landed in
    # 3.2+).  We trim to no-shared + no-tests + no-engine and run only
    # `make build_libs` to skip the apps/ subdir entirely (apps/openssl.exe
    # fails to link in 3.0.16 with no-engine: srp_lib.obj references
    # ossl_bn_group_1024 etc. that the engine path used to provide).
    #
    # We DO NOT pass no-deprecated: PSL1GHT's make_self.c uses
    # AES_encrypt() and the legacy CRYPTO_* surface, both pre-3.x APIs.
    # Stripping deprecated symbols would force an independent rewrite.
    #
    # `make install_sw` is the canonical static-lib install target but it
    # transitively builds apps/openssl.exe (broken above) — we just copy
    # libs + headers + pkg-config files manually, which is what
    # install_sw does anyway on a successful build.
    #
    # libcrypto compiles its --prefix, --openssldir and module directory in
    # as default locations (OPENSSLDIR, ENGINESDIR, MODULESDIR), so they are
    # neutral paths, not the CI build tree; the tools never read them (no
    # config file, no providers loaded).  The files are staged into
    # $DEPS_ROOT below, never installed to that prefix.
    (cd "$SRC_ROOT/openssl-${OPENSSL_VER}" && \
        ./Configure mingw64 \
            --prefix=/ps3dk-deps \
            --openssldir=/ps3dk-deps/ssl \
            --libdir=lib \
            --cross-compile-prefix="$HOST_TRIPLE-" \
            no-shared no-tests no-engine && \
        make -j"$JOBS" build_libs)

    # Stage libs + headers + pkg-config bypassing OpenSSL's install_sw.
    install -d "$DEPS_ROOT/lib" "$DEPS_ROOT/lib/pkgconfig" "$DEPS_ROOT/include/openssl"
    install -m 0644 "$SRC_ROOT/openssl-${OPENSSL_VER}/libcrypto.a"  "$DEPS_ROOT/lib/"
    install -m 0644 "$SRC_ROOT/openssl-${OPENSSL_VER}/libssl.a"     "$DEPS_ROOT/lib/"
    for pc in libcrypto.pc libssl.pc openssl.pc; do
        if [[ -f "$SRC_ROOT/openssl-${OPENSSL_VER}/$pc" ]]; then
            sed "s|^prefix=/ps3dk-deps$|prefix=$DEPS_ROOT|" "$SRC_ROOT/openssl-${OPENSSL_VER}/$pc" \
                > "$DEPS_ROOT/lib/pkgconfig/$pc"
        fi
    done
    cp -r "$SRC_ROOT/openssl-${OPENSSL_VER}/include/openssl/." "$DEPS_ROOT/include/openssl/"

    touch "$stamp"
}

# -----------------------------------------------------------------------------
# 4. libelf (static, mingw — Mike Riepe 0.8.13)
#
# Two cross-compile quirks to know about, both rooted in libelf's
# autoconf-2.13 era configure script:
#
#   * The compiler-works probe at the top of configure tests for a file
#     literally named `conftest` after linking, but mingw-w64 always
#     emits `conftest.exe`.  autoconf 2.13 hard-codes `ac_exeext=` to
#     the empty string with no host-aware override.  We sed-patch
#     configure to set it to `.exe` when invoked under this script.
#   * The K&R-style `main(){return(0);}` in the same probe is rejected
#     by gcc 14+ (default C2x: implicit-int is an error).  Building
#     under -std=gnu89 brings back the looser rules autoconf 2.13 was
#     written against.
#
# 64-bit ELF support also requires telling configure about the
# `long long` and `__int64` widths — autoconf can't run the
# sizeof-probe binaries while cross-compiling, so it defaults both
# to 0 and falls through to libelf_64bit=no, which silently strips
# Elf64_* support and breaks sprx-linker (PS3 ELFs are ELF64).  We
# pre-set ac_cv_sizeof___int64=8 / ac_cv_sizeof_long_long=8 in the
# environment so the configure cache lands on a working pick.
# -----------------------------------------------------------------------------
build_libelf() {
    local stamp="$DEPS_ROOT/.libelf-${LIBELF_VER}-stamp"
    [[ -f "$stamp" ]] && { say "libelf already built"; return 0; }

    fetch "libelf-${LIBELF_VER}.tar.gz" "$LIBELF_SHA256" "${LIBELF_URLS[@]}"
    verify_sha256 "libelf-${LIBELF_VER}.tar.gz" "$LIBELF_SHA256"
    extract_once "libelf-${LIBELF_VER}.tar.gz" "libelf-${LIBELF_VER}"

    say "Building libelf for $HOST_TRIPLE"
    local src="$SRC_ROOT/libelf-${LIBELF_VER}"
    sed -i 's/^ac_exeext=$/ac_exeext=.exe/' "$src/configure"

    local obj="$PS3_BUILD_ROOT/host-tools-windows/build/libelf-${LIBELF_VER}"
    rm -rf "$obj"
    mkdir -p "$obj"
    local build_triple
    build_triple="$(uname -m)-pc-linux-gnu"
    (cd "$obj" && \
        CC="$HOST_TRIPLE-gcc -std=gnu89" \
        AR="$HOST_TRIPLE-ar" \
        RANLIB="$HOST_TRIPLE-ranlib" \
        ac_cv_sizeof_long_long=8 \
        ac_cv_sizeof___int64=8 \
        "$src/configure" \
            --prefix="$DEPS_ROOT" \
            --build="$build_triple" \
            --host="$HOST_TRIPLE" \
            --disable-shared \
            --enable-static \
            --enable-elf64 \
            --enable-extended-format \
            --disable-nls && \
        make -j"$JOBS" && \
        make install)
    touch "$stamp"
}

# -----------------------------------------------------------------------------
# 5. Rust workspace -> .exe
#
# The Rust cross-compile needs the x86_64-pc-windows-gnu std lib.  rustup
# manages this via `rustup target add`; distro Rust packages (Arch / Fedora /
# Debian system rust) typically ship only the host target's std lib.  When
# rustup is not present and the target's std lib isn't installed, we skip
# this step rather than fail — the resulting Windows zip will warn about
# missing nidgen.exe / abi-verify.exe / coverage-report.exe at package time.
# Two recovery paths:
#   * Install rustup, then re-run: `pacman -R rust && pacman -S rustup &&
#     rustup default stable && rustup target add x86_64-pc-windows-gnu`
#   * Pull the .exe binaries from CI's build-host-tools-windows artifact
#     (uploaded by .github/workflows/release.yml) and pass the zip to
#     package-windows-release.sh via --tools-zip.
# -----------------------------------------------------------------------------
build_rust_tools() {
    say "Cross-compiling Rust workspace for x86_64-pc-windows-gnu"

    # Try to add the target via rustup if we have rustup.  No-op on distro
    # Rust where rustup isn't installed.
    if command -v rustup >/dev/null 2>&1; then
        rustup target add x86_64-pc-windows-gnu >/dev/null 2>&1 || true
    fi

    # Probe whether the target's std lib is actually installed before
    # invoking cargo — cargo's failure mode for a missing target is a wall
    # of "can't find crate for `core`" errors that's noisy and slow to
    # produce.  rustc --print target-libdir reports the path the std lib
    # *would* live at; we just check if it exists.
    local libdir
    libdir="$(rustc --print target-libdir --target x86_64-pc-windows-gnu 2>/dev/null || true)"
    if [[ -z "$libdir" || ! -d "$libdir" ]]; then
        warn "Rust x86_64-pc-windows-gnu std lib not installed — skipping nidgen/abi-verify/coverage-report .exe build."
        warn "  To enable: install rustup ('pacman -S rustup' on Arch / 'curl https://sh.rustup.rs | sh' elsewhere),"
        warn "             then 'rustup default stable && rustup target add x86_64-pc-windows-gnu'."
        warn "  Or merge CI's host-tools-windows artifact via package-windows-release.sh --tools-zip=PATH."
        return 0
    fi

    # Tell cargo which linker to use for the windows-gnu target.  The
    # mingw-w64 host gcc is the right pick — same ABI as the cross libs we
    # built above.  Cargo reads CARGO_TARGET_<TRIPLE>_LINKER (uppercased,
    # dashes -> underscores).
    export CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER="$HOST_TRIPLE-gcc"

    # Reproducible Rust host tools:
    #   -Clink-arg=-Wl,--no-insert-timestamp zeroes the PE TimeDateStamp.
    #   --remap-path-prefix strips the CARGO_HOME registry tree and the repo
    #   check-out path out of the .exe debug info (panic! locations, std paths).
    #   /rustc/<hash> is the rustc commit of std's precompiled sources — fixed
    #   for a pinned toolchain, so it is left alone.
    # strip=true (set in tools/Cargo.toml release profile) removes the local
    # debug sections.  panic is deliberately left at its default — abort
    # changes runtime behaviour and nothing reproducible requires it.
    export RUSTFLAGS="-Clink-arg=-Wl,--no-insert-timestamp --remap-path-prefix=${CARGO_HOME:-$HOME/.cargo}/registry=/cargo --remap-path-prefix=$PS3_TOOLCHAIN_ROOT=."

    bash "$PS3_TOOLCHAIN_ROOT/scripts/check-rust-version.sh"
    (cd "$PS3_TOOLCHAIN_ROOT/tools" && \
        cargo build --locked --release --workspace --target x86_64-pc-windows-gnu)

    local rust_out="$PS3_TOOLCHAIN_ROOT/tools/target/x86_64-pc-windows-gnu/release"
    # Stage whatever the workspace actually produced, rather than a hardcoded
    # list.  A hardcoded list already failed once: spu-elf-to-ppu-obj is a
    # tools/Cargo.toml workspace member and WAS cross-built by the --workspace
    # build above, but this loop named only nidgen/abi-verify/coverage-report,
    # so every Windows release silently shipped without it.  JOBBIN_WRAP then
    # had no tool at all on Windows (ps3-self.cmake prefers our Rust tool and
    # treats any external equivalent as optional), and hello-spurs-jq could
    # not build from a release zip.
    #
    # cargo places only workspace bin targets at the release root; build-script
    # and dependency artifacts live under build/ and deps/.  The specific names
    # we promise are asserted by required_bins in package-windows-release.sh,
    # so a missing tool fails validation rather than passing silently.
    local staged=0 exe
    for exe in "$rust_out"/*.exe; do
        [[ -e "$exe" ]] || continue
        install -m 0755 "$exe" "$STAGE_BIN/"
        say "  staged $(basename "$exe")"
        staged=$((staged + 1))
    done
    [[ "$staged" -gt 0 ]] || die "cargo --workspace produced no .exe in $rust_out — check the cargo log"

    # The glob above stages whatever cargo emitted; these assert that
    # "whatever cargo emitted" is in fact every [[bin]] tools/Cargo.toml
    # declares.  Without them the glob is honest but blind: it cannot tell a
    # workspace that built seven tools from one that built six, which is
    # exactly how spu-elf-to-ppu-obj went missing from every Windows release.
    #
    #   $rust_out  is the real gate.  It fails if a crate did not cross-compile
    #              or a new [[bin]] produced nothing.
    #   $STAGE_BIN is a downstream assertion on the directory that actually
    #              gets packaged.  Be clear about its value: today the glob
    #              copies from $rust_out under set -e, so any case that empties
    #              $STAGE_BIN also trips the check above it -- verified, not
    #              assumed (a binary hidden in release/deps/ fails on $rust_out
    #              first).  It earns its line by guarding the NEXT edit to the
    #              staging loop, and because $STAGE_BIN persists between runs,
    #              so it is the one directory whose contents are not implied by
    #              this run alone.
    "$script_dir/list-rust-bins.sh" --check "$rust_out"   --suffix .exe
    "$script_dir/list-rust-bins.sh" --check "$STAGE_BIN"  --suffix .exe
}

# -----------------------------------------------------------------------------
# 6. rsx-cg-compiler (CMake C++17 — independent Cg→NV40 compiler)
# -----------------------------------------------------------------------------
build_rsx_cg_compiler() {
    say "Cross-compiling rsx-cg-compiler for $HOST_TRIPLE"

    local src="$PS3_TOOLCHAIN_ROOT/tools/rsx-cg-compiler"
    local obj="$PS3_BUILD_ROOT/host-tools-windows/build/rsx-cg-compiler"

    # Inline mingw toolchain file — keeps the cross-compile self-contained and
    # avoids a top-level cmake/ toolchain file that's unrelated to the
    # Windows-toolchain CMake migration coming later (samples/CMakeLists.txt).
    local tc="$obj/mingw-toolchain.cmake"
    rm -rf "$obj"
    mkdir -p "$obj"
    cat >"$tc" <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER   $HOST_TRIPLE-gcc)
set(CMAKE_CXX_COMPILER $HOST_TRIPLE-g++)
set(CMAKE_RC_COMPILER  $HOST_TRIPLE-windres)
set(CMAKE_FIND_ROOT_PATH /usr/$HOST_TRIPLE $DEPS_ROOT)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# Reproducible CMake cross build: zero the PE TimeDateStamp and strip the CI
# tree / repo path from DWARF.  Keep -static as-is.
set(CMAKE_C_FLAGS_INIT "$REPRO_CC")
set(CMAKE_CXX_FLAGS_INIT "$REPRO_CC")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++ $REPRO_LD")
EOF

    cmake -S "$src" -B "$obj" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$tc" \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build "$obj" --target rsx-cg-compiler rsxcg2elf cgnv2elf

    # cgnv2elf.exe is the compatibility name for existing Makefiles: a real
    # copy of rsxcg2elf.exe that the build writes beside it (symlinks
    # do not survive zips).
    local exe
    for exe in rsx-cg-compiler rsxcg2elf cgnv2elf; do
        if [[ -f "$obj/$exe.exe" ]]; then
            install -m 0755 "$obj/$exe.exe" "$STAGE_BIN/"
            say "  staged $exe.exe"
        else
            warn "$exe.exe not produced"
        fi
    done
}

# -----------------------------------------------------------------------------
# 7. sprx-linker -> sprxlinker.exe (post-link ELF fixups, our fork)
#
# Lives at tools/sprx-linker/ in this repo (forked from PSL1GHT).  Single
# .c file, links against the static libelf we just cross-built.  -lelf
# resolves out of $DEPS_ROOT/lib/libelf.a; the headers we install to
# $DEPS_ROOT/include/libelf/ are reached via the -I.../include shim
# headers (libelf.h / gelf.h re-include the real ones under libelf/).
# -----------------------------------------------------------------------------
build_sprx_linker() {
    say "Cross-compiling sprxlinker.exe for $HOST_TRIPLE"

    local src="$PS3_TOOLCHAIN_ROOT/tools/sprx-linker/sprx-linker.c"
    [[ -f "$src" ]] || die "sprx-linker source missing: $src"

    "$HOST_TRIPLE-gcc" -O2 -Wall -static -static-libgcc $REPRO_CC \
        -I"$DEPS_ROOT/include" \
        "$src" \
        -L"$DEPS_ROOT/lib" -lelf $REPRO_LD \
        -o "$STAGE_BIN/sprxlinker.exe"
    say "  staged sprxlinker.exe"
}

# -----------------------------------------------------------------------------
# 7b. sfo-pkg -> pkg.exe (.pkg generation)
#
# Native replacement for pkg.py plus the pkgcrypt C extension.
# Those put a Python interpreter on the Windows FIRST-RUN path: the
# extension is ABI-locked to one interpreter version, so the zip could not
# ship a prebuilt one and setup.cmd had to compile it against whatever
# Python the user happened to have.  These have no runtime dependencies.
#
# sfo.exe IS NO LONGER BUILT HERE.  bin/sfo.exe is the Rust CLI from the
# tools/ workspace, staged by build_rust_tools above; tools/sfo-pkg/sfo.c
# stays in the repo only so the frozen golden fixtures in
# tools/sfo/tests/canonical.rs can be regenerated from the original
# implementation.  The call order is what makes dropping it mandatory rather
# than merely tidy: build_rust_tools runs BEFORE build_sfo_pkg, so a C
# sfo.exe compiled here would OVERWRITE the Rust one already staged, and the
# release would ship the retired tool under the name meant to be ours --
# silently, since both are valid executables answering the same flags.
#
# Lives at tools/sfo-pkg/ (adopted from PSL1GHT with local fixes; see that
# directory's PROVENANCE.md).  The SHA-1 is ours, so the self-test is built
# and run natively first -- a wrong digest here would silently produce
# .pkg files the PS3 rejects, which is not something to discover later.
# -----------------------------------------------------------------------------
build_sfo_pkg() {
    say "Cross-compiling pkg.exe for $HOST_TRIPLE"

    local src="$PS3_TOOLCHAIN_ROOT/tools/sfo-pkg"
    for f in pkg.c sha1.c sha1.h sha1-test.c; do
        [[ -f "$src/$f" ]] || die "sfo-pkg source missing: $src/$f"
    done

    say "  running the SHA-1 self-test (native)"
    local selftest
    selftest="$(mktemp -d)/sha1-test"
    cc -O2 -Wall -o "$selftest" "$src/sha1.c" "$src/sha1-test.c" \
        || die "sfo-pkg: SHA-1 self-test failed to build"
    "$selftest" \
        || die "sfo-pkg: SHA-1 self-test FAILED — refusing to stage pkg.exe"
    rm -rf "$(dirname "$selftest")"

    # No -Wall on pkg.c: upstream's fixed-size path buffers trip
    # -Wstringop-truncation and -Wformat-truncation, and that noise would
    # train everyone to skim past this build's output. Listed in PROVENANCE.md.
    "$HOST_TRIPLE-gcc" -O2 -static -static-libgcc $REPRO_CC \
        "$src/pkg.c" "$src/sha1.c" $REPRO_LD \
        -o "$STAGE_BIN/pkg.exe"
    say "  staged pkg.exe"

    # sfo.xml is the PARAM.SFO field template ps3_add_pkg passes with -f.
    install -m 0644 "$src/sfo.xml" "$STAGE_BIN/sfo.xml"
    say "  staged sfo.xml"
}

# -----------------------------------------------------------------------------
# 8. PSL1GHT host tools — make_self / make_self_npdrm / make_sprx / package_finalize / fself
#
#    These live in src/ps3dev/PSL1GHT/tools/ and link against gmp + libcrypto
#    (openssl) + libz (or just libz for fself).  We compile them directly
#    here against the static mingw libs we built above, bypassing PSL1GHT's
#    Linux-flavoured Makefile entirely (the Makefile picks UNAME=Linux on
#    this host and emits Linux-flavoured link flags).
# -----------------------------------------------------------------------------
build_psl1ght_tools() {
    say "Cross-compiling PSL1GHT host tools (geohot + fself)"

    ensure_psl1ght_source

    local geohot_src="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT/tools/geohot"
    local fself_src="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT/tools/fself"
    [[ -f "$geohot_src/make_self.c" ]] \
        || die "PSL1GHT geohot tools source missing after ensure_psl1ght_source — upstream layout changed?"
    [[ -d "$fself_src/source" ]] \
        || die "PSL1GHT fself source missing after ensure_psl1ght_source — upstream layout changed?"

    local cflags="-O2 -I$DEPS_ROOT/include $REPRO_CC"
    # -static-libgcc keeps libgcc_s_seh-1.dll out of the dependency list.
    # -lws2_32 is a Windows networking lib that openssl's older libs reference
    # via getaddrinfo etc.; harmless to add unconditionally.
    local ldflags="-static -static-libgcc -L$DEPS_ROOT/lib -lgmp -lcrypto -lz -lws2_32 -lcrypt32 $REPRO_LD"

    local cc="$HOST_TRIPLE-gcc"
    # make_self / make_self_npdrm from a build-tree copy with the certified-file header
    # data-length fix (scripts/gen-make-self-source.sh); -I"$geohot_src" for
    # the source's own relative includes, as for make_sprx below, and
    # -I"$script_dir" so the generated copies' #include "ps3dk-host-input-check.h"
    # (scripts/ps3dk-host-input-check.h) resolves.
    local self_src="$SRC_ROOT/make_self_fixed.c"
    "$script_dir/gen-make-self-source.sh" "$geohot_src/make_self.c" "$self_src"
    "$cc" $cflags -I"$geohot_src" -I"$script_dir" "$self_src"         $ldflags -o "$STAGE_BIN/make_self.exe"
    "$cc" $cflags -I"$geohot_src" -I"$script_dir" -DNPDRM "$self_src" $ldflags -o "$STAGE_BIN/make_self_npdrm.exe"
    # make_sprx: geohot make_self.c with the SPRX se_flags relabel.  The
    # relabel, its rationale, and both drift guards are single-sourced in
    # scripts/gen-make-sprx-source.sh, shared with build-psl1ght.sh's
    # native make_sprx step.
    local sprx_src="$SRC_ROOT/make_self_sprx.c"
    "$script_dir/gen-make-sprx-source.sh" "$geohot_src/make_self.c" "$sprx_src"
    # -I"$geohot_src" because the copy lives elsewhere and the source's own
    # includes ("include/ps3_common.h") are relative to its original directory.
    "$cc" $cflags -I"$geohot_src" -I"$script_dir" -DSPRX "$sprx_src" $ldflags -o "$STAGE_BIN/make_sprx.exe"
    # package_finalize from a copy that refuses a missing, empty, short or
    # unreadable input with one message and exit 1 (gen-package-finalize-source.sh).
    local pf_src="$SRC_ROOT/package_finalize_fixed.c"
    "$script_dir/gen-package-finalize-source.sh" "$geohot_src/package_finalize.c" "$pf_src"
    "$cc" $cflags -I"$geohot_src" -I"$script_dir" "$pf_src"  $ldflags -o "$STAGE_BIN/package_finalize.exe"
    say "  staged make_self.exe make_self_npdrm.exe make_sprx.exe package_finalize.exe"

    # fself is a small fself.elf builder; ships under tools/fself/source/.
    # It only needs zlib.  main.c comes from a corrected copy
    # (gen-fself-source.sh) that refuses a missing, empty, short or unreadable
    # input; the other three sources (self.c, tools.c, sha1.c) are upstream's,
    # unmodified — main.c never calls self_read_headers, so self.c needs no change.
    local fself_cflags="-O2 -I$fself_src/include -I$DEPS_ROOT/include -I$script_dir $REPRO_CC"
    local fself_ldflags="-static -static-libgcc -L$DEPS_ROOT/lib -lz $REPRO_LD"
    local fself_main="$SRC_ROOT/fself_main.c"
    "$script_dir/gen-fself-source.sh" "$fself_src/source/main.c" "$fself_main"
    "$cc" $fself_cflags "$fself_main" "$fself_src/source/self.c" \
        "$fself_src/source/tools.c" "$fself_src/source/sha1.c" $fself_ldflags -o "$STAGE_BIN/fself.exe"
    say "  staged fself.exe"
}

# -----------------------------------------------------------------------------
# 9. PSL1GHT legacy sample helpers: bin2s and cgcomp.
#
#    CMake sample helpers call these from $PS3DK/bin on Windows.  They are
#    small host-side tools with no dependency on the target SDK build.
# -----------------------------------------------------------------------------
build_psl1ght_legacy_tools() {
    say "Cross-compiling PSL1GHT legacy host tools (bin2s + cgcomp)"

    ensure_psl1ght_source

    local psl1ght_src="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT"
    local bin2s_src="$psl1ght_src/tools/generic/bin2s.c"
    local cgcomp_src="$psl1ght_src/tools/cgcomp"
    local cgcomp_srcs=()

    [[ -f "$bin2s_src" ]] || die "bin2s source missing: $bin2s_src"
    "$HOST_TRIPLE-gcc" -O2 -Wall -static -static-libgcc $REPRO_CC \
        "$bin2s_src" $REPRO_LD -o "$STAGE_BIN/bin2s.exe"
    say "  staged bin2s.exe"

    mapfile -t cgcomp_srcs < <(find "$cgcomp_src/source" -maxdepth 1 -name '*.cpp' -print | sort)
    [[ ${#cgcomp_srcs[@]} -gt 0 ]] || die "no cgcomp .cpp sources under $cgcomp_src/source"
    "$HOST_TRIPLE-g++" -std=c++11 -O2 -Wall -DWIN32 $REPRO_CC \
        -static -static-libgcc -static-libstdc++ \
        -I"$cgcomp_src/include" \
        "${cgcomp_srcs[@]}" \
        $REPRO_LD -o "$STAGE_BIN/cgcomp.exe"
    say "  staged cgcomp.exe"

    if [[ -f "$cgcomp_src/cg.dll" ]]; then
        install -m 0644 "$cgcomp_src/cg.dll" "$STAGE_BIN/cg.dll"
        say "  staged cg.dll"
    else
        warn "cg.dll not found next to cgcomp.exe source output. cgcomp.exe will start but legacy Cg shader samples need cg.dll beside it in the final Windows SDK."
    fi
}

# -----------------------------------------------------------------------------
# 10. psgl-shader-builder -> psgl-shader-builder.exe (fixed-function shaderlib)
# -----------------------------------------------------------------------------
build_psgl_shader_builder() {
    say "Cross-compiling psgl-shader-builder"
    local src_dir="$PS3_TOOLCHAIN_ROOT/tools/psgl-shader-builder"
    local ffp_dir="$PS3_TOOLCHAIN_ROOT/sdk/libPSGL/src"
    local src="$src_dir/psgl_shader_builder.c"
    local emit="$ffp_dir/ffp_emit.c"

    [[ -f "$src" ]] || die "psgl_shader_builder source missing: $src"
    [[ -f "$emit" ]] || die "ffp_emit source missing: $emit"

    local ver_file="$PS3_TOOLCHAIN_ROOT/tools/VERSION"
    [[ -f "$ver_file" ]] || die "tools/VERSION missing: $ver_file"
    local ver
    ver="$(tr -d ' \t\r\n' < "$ver_file")"
    [[ -n "$ver" ]] || die "tools/VERSION is empty: $ver_file"

    # REPRO_CC is the shared, space-separated list of reproducibility flags.
    # shellcheck disable=SC2086
    "$HOST_TRIPLE-gcc" -std=c11 -O2 -Wall -static -static-libgcc $REPRO_CC \
        -DPSGL_SHADER_BUILDER_VERSION="\"$ver\"" \
        -I"$ffp_dir" \
        "$src" "$emit" $REPRO_LD \
        -o "$STAGE_BIN/psgl-shader-builder.exe"
    say "  staged psgl-shader-builder.exe"
}

# -----------------------------------------------------------------------------
# 11. Host-side Python + assets that the .self / .pkg pipeline needs.
# -----------------------------------------------------------------------------
stage_python_and_assets() {
    say "Staging host Python tools + assets"

    ensure_psl1ght_source

    # The standalone CI host-tools job does not run build-psl1ght.sh, so
    # stage PSL1GHT's host-agnostic package helpers directly from source.
    # sfo.py, pkg.py, crypt.c and build_pkgcrypt.py are deliberately NOT staged
    # any more: build_sfo_pkg above ships native pkg.exe (and bin/sfo.exe is
    # the Rust CLI staged by build_rust_tools), and shipping
    # the Python pair alongside them would leave two implementations in bin/
    # with nothing saying which one the build uses. That pair is also what put
    # a Python interpreter on the Windows first-run path -- pkg.py imports
    # pkgcrypt, a C extension ABI-locked to one interpreter version, so the zip
    # could not carry a prebuilt one and setup.cmd had to compile it against
    # whatever Python the user had.
    #
    # fself.py and Struct.py stay: nothing on the first-run path executes them,
    # and replacing fself.py is separate work from this change.
    local src="$PS3_TOOLCHAIN_ROOT/src/ps3dev/PSL1GHT/tools/ps3py"
    local required_py_assets=(
        fself.py
        Struct.py
    )

    for f in "${required_py_assets[@]}"; do
        [[ -f "$src/$f" ]] || die "required PSL1GHT Python/package helper missing: $src/$f"
        install -m 0644 "$src/$f" "$STAGE_BIN/$f"
    done

    # ICON0.PNG used to be left to the release packager, on the reasoning that
    # the host-tools job had no use for it.  It is promised by the manifest as
    # host_file bin/ICON0.PNG, and that row has TWO validators against
    # DIFFERENT staging roots: package-windows-release.sh checks the final zip,
    # while release.yml checks this script's stage dir.  A promise has to be
    # true for both, so stage it here and let the packager's copy land on top
    # of an identical file.
    #
    # It is not decoration in either tree: PSL1GHT's legacy ppu_rules defaults
    # ICON0 ?= $(PS3DEV)/bin/ICON0.PNG, so the Makefile build path resolves an
    # icon from exactly this location, while ps3_add_pkg() defaults to the
    # sdk/assets/ copy.
    local icon_src="$PS3_TOOLCHAIN_ROOT/sdk/assets/ICON0.PNG"
    [[ -f "$icon_src" ]] || die "sdk/assets/ICON0.PNG missing — bin/ICON0.PNG is a required artifact"
    install -m 0644 "$icon_src" "$STAGE_BIN/ICON0.PNG"
    say "  staged ICON0.PNG"
    install -m 0755 "$PS3_TOOLCHAIN_ROOT/scripts/ppu-packed-arg-scan.py" "$STAGE_BIN/ppu-packed-arg-scan.py"
    say "  staged ppu-packed-arg-scan.py"
    # Make the Python entry point executable so it can be invoked directly when
    # Python is on PATH (Windows still respects the +x bit).
    chmod +x "$STAGE_BIN/fself.py"

    # $STAGE_BIN persists between runs and the packager copies it wholesale, so
    # merely no longer staging a file does NOT get it out of the release --
    # yesterday's copy sits there and ships. Remove the ones this build
    # deliberately dropped.
    local obsolete
    for obsolete in pkg.py sfo.py crypt.c build_pkgcrypt.py; do
        if [[ -e "$STAGE_BIN/$obsolete" ]]; then
            rm -f "$STAGE_BIN/$obsolete"
            say "  removed stale $obsolete from the stage"
        fi
    done
}

# -----------------------------------------------------------------------------
# GNU make (make.exe) and the ppu-*/spu-* name forwarder (tool-alias.exe).
# The packager copies tool-alias.exe to one ppu-<tool>.exe / spu-<tool>.exe
# per toolchain program; see tools/tool-alias/tool-alias.c.
# -----------------------------------------------------------------------------
build_gnu_make() {
    # The stamp names the prefix too: a make built with the old build-tree
    # prefix must not be reused.
    local stamp="$DEPS_ROOT/.make-${MAKE_VER}-prefix-usr-local-stamp"
    if [[ ! -f "$stamp" ]]; then
        fetch "make-${MAKE_VER}.tar.gz" "$MAKE_SHA256" "${MAKE_URLS[@]}"
        verify_sha256 "make-${MAKE_VER}.tar.gz" "$MAKE_SHA256"
        extract_once "make-${MAKE_VER}.tar.gz" "make-${MAKE_VER}"
        say "Building GNU make ${MAKE_VER} for $HOST_TRIPLE"
        rm -rf "$SRC_ROOT/make-build"
        mkdir -p "$SRC_ROOT/make-build"
        (cd "$SRC_ROOT/make-build" && \
            "$SRC_ROOT/make-${MAKE_VER}/configure" --host="$HOST_TRIPLE" \
                --prefix=/usr/local --disable-nls --without-guile \
                CFLAGS="-O2 $REPRO_CC" LDFLAGS="-static -static-libgcc $REPRO_LD" && \
            make -j"$JOBS")
        touch "$stamp"
    fi
    install -m 0755 "$SRC_ROOT/make-build/make.exe" "$STAGE_BIN/make.exe"
    say "  staged make.exe"
}

build_tool_alias() {
    "$HOST_TRIPLE-gcc" -O2 -Wall -municode -s -static -static-libgcc $REPRO_CC \
        "$PS3_TOOLCHAIN_ROOT/tools/tool-alias/tool-alias.c" $REPRO_LD \
        -o "$STAGE_BIN/tool-alias.exe"
    say "  staged tool-alias.exe"
}

# -----------------------------------------------------------------------------
# Run.
# -----------------------------------------------------------------------------
say "=== Windows host-tools cross-build ==="
say "deps prefix: $DEPS_ROOT"
say "stage:       $STAGE_BIN"

build_zlib
build_gmp
build_openssl
build_libelf
build_rust_tools
build_rsx_cg_compiler
build_sprx_linker
build_sfo_pkg
build_psl1ght_tools
build_psl1ght_legacy_tools
build_psgl_shader_builder
build_gnu_make
build_tool_alias
stage_python_and_assets

say "=== Done ==="
ls -lh "$STAGE_BIN" 2>/dev/null || true
say "Run package-windows-release.sh — it picks $STAGE_BIN up automatically."
