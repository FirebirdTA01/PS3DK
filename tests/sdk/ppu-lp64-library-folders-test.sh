#!/usr/bin/env bash
# The library folders on the link line (gcc-16.x 0100): an LP64 link searches
# DIR/lp64 and then DIR for every -LDIR, in the order of the command line, so a
# Makefile that passes -L.../ppu/lib itself links the LP64 libraries.  An ILP32
# link takes the folders as they are.
#
# Only reads the link command (-###); nothing is linked.
# usage: ppu-lp64-library-folders-test.sh [--ps3dev DIR]
#   Default $PS3DEV; skips without it, or when its compiler is older than the
#   change.  A named DIR never skips.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev=${PS3DEV:-}; named=0
while [ $# -gt 0 ]; do
    case $1 in
        --ps3dev) ps3dev=$2; named=1; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]"; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "SKIP: ppu-lp64-library-folders-test (set PS3DEV)"; exit 0; }
cc=$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc; [ -x "$cc" ] || cc=$cc.exe
[ -x "$cc" ] || { echo "ppu-lp64-library-folders: no compiler under $ps3dev"; exit 2; }
if [ $named -eq 0 ] && ! "$cc" -dumpspecs | grep -q 'L%\*/lp64'; then
    echo "SKIP: ppu-lp64-library-folders-test (a compiler without the change)"; exit 0
fi
export PS3DK=${PS3DK:-$ps3dev/ps3dk}   # the link specs read it
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
echo 'int main(void) { return 0; }' > "$work/m.c"
status=0
row() {   # WHAT WANT OPTION...: the order in which -l names search /one and /two
    local what=$1 want=$2 got; shift 2
    got=$("$cc" "$@" -### "$work/m.c" -o "$work/m" 2>&1 | grep -E 'collect2' | tr ' ' '\n' | tr -d '"' \
          | grep -E '^-L/(one|two)(/lp64)?$' | awk '!seen[$0]++' | sed 's/^-L//' | tr '\n' ' ')
    got=${got% }
    if [ "$got" = "$want" ]; then echo "ppu-lp64-library-folders: ok   $what"
    else echo "ppu-lp64-library-folders: FAIL $what: searched '$got', expected '$want'"; status=1; fi
}
row "LP64: the lp64 folder of each directory first"   "/one/lp64 /one /two/lp64 /two" -mlp64 -L/one -L/two
row "LP64: the same with -L and the name apart"       "/one/lp64 /one /two/lp64 /two" -mlp64 -L /one -L /two
row "PSL1GHT mode is LP64"                            "/one/lp64 /one"                -mpsl1ght -L/one
row "ILP32: the directories as they are"              "/one /two"                     -L/one -L/two
row "PSL1GHT mode with -mno-lp64 is ILP32"            "/one"                          -mpsl1ght -mno-lp64 -L/one
[ $status -eq 0 ] && echo "ppu-lp64-library-folders-test: PASS" || echo "ppu-lp64-library-folders-test: FAIL"
exit $status
