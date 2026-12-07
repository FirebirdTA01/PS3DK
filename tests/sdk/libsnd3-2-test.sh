#!/usr/bin/env bash
# Verify libsnd3 Batch 2 (34 voice-management symbols):
#   1. On a host with a C compiler, compiles sdk/libsnd3/*.c with
#      samples/audio/hello-snd3-2/source/main.c and tests/sdk/libsnd3-2-host.c
#      using -DATTRIBUTE_PRXPTR= -Wall -Wextra -Werror and runs both suites.
#   2. When PS3DEV (or --ps3dev) is provided, checks that both ILP32 and LP64
#      libsnd3.a archives define all 34 Batch 2 symbols and that C11 + C++17
#      callers compile cleanly against <cell/snd3.h>.
#
# usage: libsnd3-2-test.sh [--ps3dev DIR] [--lib32 FILE] [--lib64 FILE] [--include DIR]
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
fail() { echo "libsnd3-2: FAIL: $*"; status=1; }
ok() { echo "libsnd3-2: ok   $*"; }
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
           "$root/samples/audio/hello-snd3-2/source/main.c" \
           -lm -o "$work/host-snd3-2" > "$work/host.log" 2>&1; then
        if out=$("$work/host-snd3-2" 2>&1); then
            echo "$out" | grep -q '^SND3_2_OK checks=' \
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
           "$root/tests/sdk/libsnd3-2-host.c" \
           -lm -o "$work/host-snd3-2-controls" > "$work/host-ctrl.log" 2>&1; then
        if out=$("$work/host-snd3-2-controls" 2>&1); then
            echo "$out" | grep -q '^SND3_2_HOST_OK checks=' \
                && ok "host control run ($out)" \
                || fail "host control run unexpected output: $out"
        else
            fail "host control run failed: $out"
        fi
    else
        fail "host control compile: $(head -n 5 "$work/host-ctrl.log" | tr '\n' ' ')"
    fi
else
    echo "libsnd3-2: SKIP host run (no $host_cc on PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "libsnd3-2: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "libsnd3-2: PASS"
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
_cellSnd3VoiceAllKeyOff
_cellSnd3VoiceAllocVoice
_cellSnd3VoiceGetEndFlag
_cellSnd3VoiceGetEnvelope
_cellSnd3VoiceGetNoteOnCommon
_cellSnd3VoiceGetStatus
_cellSnd3VoiceGetVoiceByChannel
_cellSnd3VoiceGetVoiceByChannel2
_cellSnd3VoiceGetVoiceByGroup
_cellSnd3VoiceGetVoiceByID
_cellSnd3VoiceGetVoiceByMidi
_cellSnd3VoiceGetVoiceStatus
_cellSnd3VoiceInit
_cellSnd3VoiceKeyOnByTone
_cellSnd3VoiceKeyoff
_cellSnd3VoiceNoteOff
_cellSnd3VoiceNoteOn
_cellSnd3VoiceNoteOnByTone
_cellSnd3VoiceRefresh
_cellSnd3VoiceRefreshEnv
_cellSnd3VoiceSetPan
_cellSnd3VoiceSetPanEx
_cellSnd3VoiceSetPanpot
_cellSnd3VoiceSetPanpotEx
_cellSnd3VoiceSetPitch
_cellSnd3VoiceSetPitchBend
_cellSnd3VoiceSetReserveMode
_cellSnd3VoiceSetReservedVoice
_cellSnd3VoiceSetSustain
_cellSnd3VoiceSetSustainHold
_cellSnd3VoiceSetVelocity
_cellSnd3VoiceSetVoicePitch
_cellSnd3VoiceSetVoiceVelocity
cellSnd3VoiceGetEndFlag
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
    [ -z "$missing" ] && ok "$abi archive defines all 34 Batch 2 symbols" || fail "$abi missing:$missing"
done

cat > "$work/all.c" <<'EOF'
#include <cell/snd3.h>

static uint8_t hd3_stub[64], bd3_stub[32];

int main(void)
{
    CellSnd3KeyOnParam kp = { 100, 64, 64, 0 };
    Ps3dkSnd3VoiceNoteCommon common;
    uint32_t v = 0, st = 0, ef = 0, list[4], cnt = 0;
    uint16_t env = 0;
    int rc = 0;

    rc |= _cellSnd3VoiceInit(8);
    rc |= _cellSnd3VoiceSetReservedVoice(7, 1);
    rc |= _cellSnd3VoiceSetReserveMode(7, 0);
    rc |= _cellSnd3VoiceAllocVoice(64, 0, &v);
    rc |= _cellSnd3VoiceGetNoteOnCommon(hd3_stub, sizeof(hd3_stub),
                                        bd3_stub, sizeof(bd3_stub),
                                        0, 60, &kp, &common);
    rc |= _cellSnd3VoiceNoteOnByTone(0, hd3_stub, sizeof(hd3_stub),
                                     bd3_stub, sizeof(bd3_stub),
                                     0, 60, 1, &kp);
    rc |= _cellSnd3VoiceKeyOnByTone(0, hd3_stub, sizeof(hd3_stub),
                                    bd3_stub, sizeof(bd3_stub),
                                    0, 2, &kp);
    rc |= _cellSnd3VoiceNoteOn(hd3_stub, sizeof(hd3_stub),
                               bd3_stub, sizeof(bd3_stub),
                               0, 60, 3, 0, 0, &kp, &v);
    rc |= _cellSnd3VoiceSetPitch(0, 0x1000);
    rc |= _cellSnd3VoiceSetVoicePitch(0, 0x1000);
    rc |= _cellSnd3VoiceSetPitchBend(0, 8192);
    rc |= _cellSnd3VoiceSetVelocity(0, 100);
    rc |= _cellSnd3VoiceSetVoiceVelocity(0, 100);
    rc |= _cellSnd3VoiceSetPan(0, 64);
    rc |= _cellSnd3VoiceSetPanpot(0, 64);
    rc |= _cellSnd3VoiceSetPanEx(0, 64);
    rc |= _cellSnd3VoiceSetPanpotEx(0, 64);
    rc |= _cellSnd3VoiceSetSustain(0, 1);
    rc |= _cellSnd3VoiceSetSustainHold(0, 0);
    rc |= _cellSnd3VoiceRefresh();
    rc |= _cellSnd3VoiceRefreshEnv();
    rc |= _cellSnd3VoiceGetStatus(0, &st);
    rc |= _cellSnd3VoiceGetVoiceStatus(0);
    rc |= _cellSnd3VoiceGetEnvelope(0, &env);
    rc |= _cellSnd3VoiceGetEndFlag(0, &ef);
    rc |= cellSnd3VoiceGetEndFlag(0);
    rc |= _cellSnd3VoiceGetVoiceByID(1, list, 4, &cnt);
    rc |= _cellSnd3VoiceGetVoiceByGroup(1, list, 4, &cnt);
    rc |= _cellSnd3VoiceGetVoiceByMidi(0, 60, list, 4, &cnt);
    rc |= _cellSnd3VoiceGetVoiceByChannel(0, list, 4, &cnt);
    rc |= _cellSnd3VoiceGetVoiceByChannel2(0, 0, list, 4, &cnt);
    rc |= _cellSnd3VoiceKeyoff(0);
    rc |= _cellSnd3VoiceNoteOff(0, 0, 60);
    rc |= _cellSnd3VoiceAllKeyOff();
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

[ "$status" -eq 0 ] && echo "libsnd3-2: PASS"
exit "$status"
