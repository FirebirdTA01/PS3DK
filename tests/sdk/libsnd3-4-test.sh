#!/usr/bin/env bash
# Verify libsnd3 Batch 4 (26 SMF sequencer core symbols: 25 internal
# _cellSnd3Smf* functions + undocumented cellSnd3SMFSetPlayPitch):
#   1. On a host with a C compiler, compiles all 7 sdk/libsnd3/*.c files with
#      samples/audio/hello-snd3-4/source/main.c and tests/sdk/libsnd3-4-host.c
#      using -DATTRIBUTE_PRXPTR= -Wall -Wextra -Werror and runs both suites.
#   2. When PS3DEV (or --ps3dev) is provided, checks that both ILP32 and LP64
#      libsnd3.a archives define all 26 Batch 4 symbols and that C11 + C++17
#      callers compile cleanly against <cell/snd3.h>.
#
# usage: libsnd3-4-test.sh [--ps3dev DIR] [--lib32 FILE] [--lib64 FILE] [--include DIR]
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ps3dev="${PS3DEV:-}"
lib32=""
lib64=""
inc_override=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --lib32) lib32="$2"; shift 2 ;;
        --lib64) lib64="$2"; shift 2 ;;
        --include) inc_override="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--lib32 FILE] [--lib64 FILE] [--include DIR]" >&2; exit 2 ;;
    esac
done
status=0
fail() { echo "libsnd3-4: FAIL: $*"; status=1; }
ok() { echo "libsnd3-4: ok   $*"; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

host_cc="${CC:-cc}"
if command -v "$host_cc" > /dev/null 2>&1; then
    if "$host_cc" -std=c11 -O2 -Wall -Wextra -Werror \
           -DATTRIBUTE_PRXPTR= \
           -idirafter "$root/sdk/include" \
           "$root/sdk/libsnd3/sdhd3.c" \
           "$root/sdk/libsnd3/util.c" \
           "$root/sdk/libsnd3/queue.c" \
           "$root/sdk/libsnd3/com.c" \
           "$root/sdk/libsnd3/voice.c" \
           "$root/sdk/libsnd3/core.c" \
           "$root/sdk/libsnd3/smf.c" \
           "$root/samples/audio/hello-snd3-4/source/main.c" \
           -lm -o "$work/host-snd3-4" > "$work/host.log" 2>&1; then
        if out=$("$work/host-snd3-4" 2>&1); then
            echo "$out" | grep -q '^SND3_4_OK checks=' \
                && ok "host sample run ($out)" \
                || fail "host sample run unexpected output: $out"
        else
            fail "host sample run failed: $out"
        fi
    else
        fail "host sample compile: $(head -n 5 "$work/host.log" | tr '\n' ' ')"
    fi

    if "$host_cc" -std=c11 -O2 -Wall -Wextra -Werror \
           -DATTRIBUTE_PRXPTR= \
           -idirafter "$root/sdk/include" \
           "$root/sdk/libsnd3/sdhd3.c" \
           "$root/sdk/libsnd3/util.c" \
           "$root/sdk/libsnd3/queue.c" \
           "$root/sdk/libsnd3/com.c" \
           "$root/sdk/libsnd3/voice.c" \
           "$root/sdk/libsnd3/core.c" \
           "$root/sdk/libsnd3/smf.c" \
           "$root/tests/sdk/libsnd3-4-host.c" \
           -lm -o "$work/host-snd3-4-controls" > "$work/host-ctrl.log" 2>&1; then
        if command -v timeout > /dev/null 2>&1; then
            out=$(timeout 10 "$work/host-snd3-4-controls" 2>&1)
            rc=$?
        else
            out=$("$work/host-snd3-4-controls" 2>&1)
            rc=$?
        fi
        if [ "$rc" -eq 0 ]; then
            echo "$out" | grep -q '^SND3_4_HOST_OK checks=' \
                && ok "host control run ($out)" \
                || fail "host control run unexpected output: $out"
        else
            fail "host control run failed: $out"
        fi
    else
        fail "host control compile: $(head -n 5 "$work/host-ctrl.log" | tr '\n' ' ')"
    fi
else
    echo "libsnd3-4: SKIP host run (no $host_cc on PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "libsnd3-4: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "libsnd3-4: PASS"
    exit "$status"
fi
sdk="${PS3DK:-$ps3dev/ps3dk}"
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
nm="$ps3dev/ppu/bin/powerpc64-ps3-elf-nm"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } && { [ -x "$nm" ] || [ -x "$nm.exe" ]; } \
    || { fail "no PPU compiler under $ps3dev"; exit 1; }
lib32="${lib32:-$sdk/ppu/lib/libsnd3.a}"
lib64="${lib64:-$sdk/ppu/lib/lp64/libsnd3.a}"

symbols="
_cellSnd3SmfAddTempo
_cellSnd3SmfAtick
_cellSnd3SmfBindSmf
_cellSnd3SmfGetChannelMuteBit
_cellSnd3SmfGetKeyonID
_cellSnd3SmfGetPlayPanpot
_cellSnd3SmfGetPlayPanpotEx
_cellSnd3SmfGetPlayStatus
_cellSnd3SmfGetPlayVelocity
_cellSnd3SmfGetTempo
_cellSnd3SmfInit
_cellSnd3SmfPause
_cellSnd3SmfPlay
_cellSnd3SmfPlayEx
_cellSnd3SmfResetChannelMute
_cellSnd3SmfResume
_cellSnd3SmfSetChannelMute
_cellSnd3SmfSetChannelMuteBit
_cellSnd3SmfSetHdId
_cellSnd3SmfSetPlayPanpot
_cellSnd3SmfSetPlayPanpotEx
_cellSnd3SmfSetPlayPitch
_cellSnd3SmfSetPlayVelocity
_cellSnd3SmfStop
_cellSnd3SmfUnbindSmf
cellSnd3SMFSetPlayPitch
"

for abi_pair in "ilp32:$lib32:" "lp64:$lib64:-mlp64"; do
    abi="${abi_pair%%:*}"
    rest="${abi_pair#*:}"
    lib="${rest%%:*}"
    flag="${rest#*:}"
    if [ ! -f "$lib" ]; then
        fail "$abi: missing $lib"
        continue
    fi
    "$nm" -g --defined-only "$lib" 2>&1 | tr -d '\r' | awk 'NF == 3 && ($2 == "T" || $2 == "D") { print $3 }' | sort > "$work/def-$abi.txt"
    missing=""
    for name in $symbols; do
        grep -qx "$name" "$work/def-$abi.txt" || missing="$missing $name"
    done
    [ -z "$missing" ] && ok "$abi archive defines all 26 Batch 4 symbols" || fail "$abi missing:$missing"
done

cat > "$work/all.c" <<'EOF'
#include <cell/snd3.h>

static uint8_t smf_stub[32];

int main(void)
{
    uint32_t id = 0, mbit = 0;
    int rc = 0;

    rc |= _cellSnd3SmfInit();
    rc |= _cellSnd3SmfBindSmf(smf_stub, sizeof(smf_stub), 0);
    rc |= _cellSnd3SmfSetHdId(0, 0);
    rc |= _cellSnd3SmfPlay(0, 120, 64, 1);
    rc |= _cellSnd3SmfPlayEx(0, 120, 64, 64, PS3DK_SND3_SMF_INFINITY);
    rc |= _cellSnd3SmfAtick(0);
    rc |= _cellSnd3SmfPause(0);
    rc |= _cellSnd3SmfResume(0);
    rc |= _cellSnd3SmfGetPlayStatus(0);
    rc |= _cellSnd3SmfGetKeyonID(0, 0, &id);
    rc |= _cellSnd3SmfSetPlayVelocity(0, 100);
    rc |= _cellSnd3SmfGetPlayVelocity(0);
    rc |= _cellSnd3SmfSetPlayPanpot(0, 64);
    rc |= _cellSnd3SmfGetPlayPanpot(0);
    rc |= _cellSnd3SmfSetPlayPanpotEx(0, 64);
    rc |= _cellSnd3SmfGetPlayPanpotEx(0);
    rc |= _cellSnd3SmfSetPlayPitch(0, 0);
    rc |= cellSnd3SMFSetPlayPitch(0, 0);
    rc |= _cellSnd3SmfAddTempo(0, 0);
    rc |= _cellSnd3SmfGetTempo(0);
    rc |= _cellSnd3SmfSetChannelMute(0, 0);
    rc |= _cellSnd3SmfResetChannelMute(0, 0);
    rc |= _cellSnd3SmfSetChannelMuteBit(0, 0);
    rc |= _cellSnd3SmfGetChannelMuteBit(0, &mbit);
    rc |= _cellSnd3SmfStop(0);
    rc |= _cellSnd3SmfUnbindSmf(0);
    return rc != 0;
}
EOF
cp "$work/all.c" "$work/all.cpp"

inc_flags="-I$sdk/ppu/include"
[ -n "$inc_override" ] && inc_flags="-I$inc_override $inc_flags"

for abi_pair in "ilp32:$lib32:" "lp64:$lib64:-mlp64"; do
    abi="${abi_pair%%:*}"
    rest="${abi_pair#*:}"
    lib="${rest%%:*}"
    flag="${rest#*:}"
    [ -f "$lib" ] || continue
    for src in all.c all.cpp; do
        compiler="$cc"
        std_flag="-std=c11"
        if [ "$src" = "all.cpp" ]; then
            compiler="$cxx"
            std_flag="-std=c++17"
        fi
        if "$compiler" $flag -O2 -Wall -Wextra -Werror $std_flag $inc_flags \
               -c "$work/$src" -o "$work/$abi-$src.o" > "$work/$abi-$src.log" 2>&1; then
            ok "$abi $src compiles clean"
        else
            fail "$abi $src compile: $(head -n 3 "$work/$abi-$src.log" | tr '\n' ' ')"
        fi
    done
done

[ "$status" -eq 0 ] && echo "libsnd3-4: PASS"
exit "$status"
