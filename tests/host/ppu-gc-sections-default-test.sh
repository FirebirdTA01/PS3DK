#!/usr/bin/env bash
# The PPU toolchain files link executables with --gc-sections by default; PS3_NO_GC_SECTIONS=ON turns it off; PRX
# modules always link with --no-gc-sections after it.
#
#   1. Each toolchain file (ILP32, LP64), configured into a languages-NONE project with a dummy PS3DEV: the executable
#      link flags end in --gc-sections by default and carry no --gc-sections with -DPS3_NO_GC_SECTIONS=ON.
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
message(STATUS "LINKFLAGS=[${CMAKE_EXE_LINKER_FLAGS_INIT}]")
CM

flags() {  # toolchain-file extra-args...
    local tc="$1"; shift
    local b="$work/b$RANDOM$RANDOM"
    PS3DEV="$work/ps3dev" PS3DK="$work/ps3dev/ps3dk" cmake -S "$work/src" -B "$b" \
        -DCMAKE_TOOLCHAIN_FILE="$root/cmake/$tc" "$@" > "$b.log" 2>&1 || { echo "CONFIGURE-FAILED"; return; }
    sed -n 's/^-- LINKFLAGS=\[\(.*\)\]$/\1/p' "$b.log"
}

for tc in ps3-ppu-toolchain.cmake ps3-ppu-toolchain-lp64.cmake; do
    f=$(flags "$tc")
    case "$f" in
        CONFIGURE-FAILED|"") fail "$tc: default configure failed or printed no flags" ;;
        *" -Wl,--gc-sections") ok "$tc: default link flags end in -Wl,--gc-sections" ;;
        *) fail "$tc: default link flags lack a trailing -Wl,--gc-sections: [$f]" ;;
    esac
    f=$(flags "$tc" -DPS3_NO_GC_SECTIONS=ON)
    case "$f" in
        CONFIGURE-FAILED|"") fail "$tc: opt-out configure failed or printed no flags" ;;
        *gc-sections*) fail "$tc: PS3_NO_GC_SECTIONS=ON still links with gc-sections: [$f]" ;;
        *-ffunction-sections*) ok "$tc: PS3_NO_GC_SECTIONS=ON drops --gc-sections, keeps the machdep flags" ;;
        *) fail "$tc: opt-out flags lost the machdep flags: [$f]" ;;
    esac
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
