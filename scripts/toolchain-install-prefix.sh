# shellcheck shell=bash
# toolchain-install-prefix.sh - sourced by build-{ppu,spu}-toolchain.sh.
#
# GCC, binutils and GDB compile their configure --prefix in (default search
# directories, the linker scripts' SEARCH_DIR lines, `gcc -v`).  A native
# build runs its tools from the install tree during the build, so it keeps
# the real prefix.  The Windows cross build compiles in a neutral
# /ps3dev/<target> instead of the CI stage directory and installs through
# DESTDIR into the stage: the tools find their own files relative to the
# .exe, so the compiled-in prefix is only a fallback that does not exist on
# a user's machine either way.  Callers set PREFIX (where the files go) and
# CONF_PREFIX (what is compiled in), and use the two functions below.

# install_into_prefix <obj> <make target>...: make install, landing the files
# under $PREFIX whatever CONF_PREFIX says.
install_into_prefix() {
    local obj="$1"; shift
    if [[ "$CONF_PREFIX" == "$PREFIX" ]]; then
        (cd "$obj" && make "$@")
        return
    fi
    local dest="$obj/.destdir"
    rm -rf "$dest"
    (cd "$obj" && make DESTDIR="$dest" "$@")
    [[ -d "$dest$CONF_PREFIX" ]] || die "make $* with DESTDIR=$dest installed nothing under $dest$CONF_PREFIX"
    mkdir -p "$PREFIX"
    cp -a "$dest$CONF_PREFIX/." "$PREFIX/"
    rm -rf "$dest"
}

# configure_script <obj> <src>: the configure script to run from <obj>.  In a
# cross build it is relative to <obj>, so the "Configured with:" line that
# `gcc -v` prints carries no build-tree path.
configure_script() {
    if [[ "$CONF_PREFIX" == "$PREFIX" ]]; then
        printf '%s/configure\n' "$2"
    else
        printf '%s/configure\n' "$(realpath --relative-to="$1" "$2")"
    fi
}
