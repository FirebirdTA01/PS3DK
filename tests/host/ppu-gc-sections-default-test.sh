#!/usr/bin/env bash
# The PPU toolchain files link executables with --gc-sections by default; PS3_NO_GC_SECTIONS=ON turns it off; PRX
# modules always link with --no-gc-sections after it.
#
#   1. Each toolchain file (ILP32, LP64), configured into a languages-NONE project with a dummy PS3DEV: the directory
#      link options are -Wl,--gc-sections by default and empty with -DPS3_NO_GC_SECTIONS=ON, also when the option is
#      flipped in an existing build directory (on, then off again); the machdep flags never carry gc-sections
#      (CMAKE_EXE_LINKER_FLAGS_INIT reaches the cache only on the first configure, so an option there would ignore
#      a later -DPS3_NO_GC_SECTIONS).
#   2. ps3_add_prx adds -Wl,--no-gc-sections to the module's link options.
#
# usage: ppu-gc-sections-default-test.sh   Exit 0 pass, 1 fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
status=0; n=0; bad=0
ok()   { n=$((n+1)); echo "ppu-gc-sections-default: ok   $*"; }
fail() { n=$((n+1)); bad=$((bad+1)); echo "ppu-gc-sections-default: FAIL $*"; status=1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
command -v cmake >/dev/null || { echo "ppu-gc-sections-default: FAIL cmake not found"; exit 1; }

mkdir -p "$work/src" "$work/ps3dev/ppu/bin"
cat > "$work/src/CMakeLists.txt" <<'CM'
cmake_minimum_required(VERSION 3.20)
project(gcprobe NONE)
get_directory_property(_lo LINK_OPTIONS)
message(STATUS "LINKFLAGS=[${CMAKE_EXE_LINKER_FLAGS_INIT}|${_lo}]")
CM

flags() {  # build-dir toolchain-file extra-args...
    local b="$1" tc="$2"; shift 2
    PS3DEV="$work/ps3dev" PS3DK="$work/ps3dev/ps3dk" cmake -S "$work/src" -B "$b" \
        -DCMAKE_TOOLCHAIN_FILE="$root/cmake/$tc" "$@" > "$b.log" 2>&1 || { echo "CONFIGURE-FAILED"; return; }
    sed -n 's/^-- LINKFLAGS=\[\(.*\)\]$/\1/p' "$b.log"
}
check() {  # label flags want(on|off)
    local label="$1" f="$2" want="$3" init="${2%%|*}" opts="${2#*|}"
    case "$f" in CONFIGURE-FAILED|"") fail "$label: configure failed or printed no flags"; return ;; esac
    case "$init" in *gc-sections*) fail "$label: the machdep link flags carry gc-sections: [$init]"; return ;; esac
    case "$init" in *-ffunction-sections*) ;; *) fail "$label: the machdep link flags are missing: [$init]"; return ;; esac
    if [ "$want" = on ] && [ "$opts" = "-Wl,--gc-sections" ]; then ok "$label: link options -Wl,--gc-sections"
    elif [ "$want" = off ] && [ -z "$opts" ]; then ok "$label: no gc-sections link option"
    else fail "$label: want $want, link options [$opts]"; fi
}

for tc in ps3-ppu-toolchain.cmake ps3-ppu-toolchain-lp64.cmake; do
    check "$tc default" "$(flags "$work/d-$tc" "$tc")" on
    check "$tc PS3_NO_GC_SECTIONS=ON" "$(flags "$work/o-$tc" "$tc" -DPS3_NO_GC_SECTIONS=ON)" off
    b="$work/r-$tc"
    flags "$b" "$tc" > /dev/null
    check "$tc reconfigured ON" "$(flags "$b" "$tc" -DPS3_NO_GC_SECTIONS=ON)" off
    check "$tc reconfigured OFF again" "$(flags "$b" "$tc" -DPS3_NO_GC_SECTIONS=OFF)" on
done

# 2. The module link options (the ps3_add_prx target_link_options block).
blk=$(awk '/^function\(ps3_add_prx /{f=1} f && /target_link_options\(\$\{target\} PRIVATE/{g=1} g{print} g && /\)$/{exit}' \
      "$root/cmake/ps3-self.cmake")
if printf '%s\n' "$blk" | grep -q '"-Wl,--no-gc-sections")$'; then
    ok "ps3_add_prx: the module link options end with -Wl,--no-gc-sections"
else
    fail "ps3_add_prx: -Wl,--no-gc-sections is not the last module link option"
fi

echo "ppu-gc-sections-default: $n checks, $((n-bad)) pass, $bad fail"
exit $status
