#!/usr/bin/env bash
# C++: every context-taking cellGcm command can be called without the context,
# and the default-argument, NULL and context-callback forms compile.  C++98 and
# C++17, both PPU data models.
#
# usage: gcm-contextless-overloads-test.sh [--ps3dev DIR] [--include DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; inc="$root/sdk/include"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) inc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "gcm-contextless-overloads: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
py=$(command -v python3 || command -v python) || { echo "gcm-contextless-overloads: FAIL: no python"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/use.cpp" <<'CPP'
#include <cell/gcm.h>
static int32_t refill(CellGcmContextData *, uint32_t) { return 0; }
void use(CellGcmContextData *c, const uint32_t *words, const void *data)
{
    cellGcmSetAlphaFunc(CELL_GCM_GREATER, 0);
    cellGcmSetAlphaFunc(c, CELL_GCM_GREATER, 0);
    cellGcmInlineTransfer(0x100, data, 32);
    cellGcmInlineTransfer(0x100, data, 32, CELL_GCM_LOCATION_MAIN);
    cellGcmSetWaitForIdle();
    cellGcmSetRestartIndexEnable(CELL_GCM_TRUE);
    cellGcmSetupContextData(c, words, 0x2000, &refill);
    cellGcmSetupContextData(c, words, 0x2000, NULL);
    cellGcmSetUserCallback(refill);
    cellGcmSetUserCallback(NULL);
}
static int32_t plain(gcmContextData *, uint32_t) { return 0; }
void use_plain(CellGcmContextData *c, const uint32_t *words)
{
    cellGcmSetupContextData(c, words, 0x2000, plain);
    cellGcmSetUserCallback(&plain);
}
struct Prefix { uint32_t words[2]; };
struct Offset : Prefix, CellGcmContextData {};
struct Same : CellGcmContextData {};
#ifdef WRONG
static int32_t other(WRONG *, uint32_t) { return 0; }
#ifdef USER
void wrong() { cellGcmSetUserCallback(other); }
#else
void wrong(CellGcmContextData *c, const uint32_t *words) { cellGcmSetupContextData(c, words, 0, other); }
#endif
#endif
CPP
bad=0
for abi in "" -mlp64; do
    for std in gnu++98 gnu++17; do
        row="$std ${abi:-ilp32}"
        "$cxx" $abi -std=$std -I"$inc" -E -P -x c++ - <<< '#include <cell/gcm.h>' 2> "$work/err" |
            "$py" -I "$root/tests/sdk/gcm-contextless-overloads-test.py" > "$work/out"
        if [ "${PIPESTATUS[1]}" != 0 ]; then echo "gcm-contextless-overloads: FAIL $row:"; head -8 "$work/out"; bad=1; fi
        if ! "$cxx" $abi -std=$std -Wall -Werror -I"$inc" -fsyntax-only "$work/use.cpp" 2> "$work/err"; then
            echo "gcm-contextless-overloads: FAIL $row: $(grep -m1 error "$work/err")"; bad=1
        fi
        # a context at an offset in the type would reach the callback as a wrong pointer
        for type in "struct NotAContext" Offset Same; do
            for call in "" -DUSER; do
                if "$cxx" $abi -std=$std "-DWRONG=$type" $call -I"$inc" -fsyntax-only "$work/use.cpp" 2> /dev/null; then
                    echo "gcm-contextless-overloads: FAIL $row: a callback for $type was accepted ${call:+by cellGcmSetUserCallback}"; bad=1
                fi
            done
        done
    done
done
[ $bad -eq 0 ] && echo "PASS: gcm-contextless-overloads-test ($(head -1 "$work/out"))" ||
    { echo "FAIL: gcm-contextless-overloads-test"; exit 1; }
