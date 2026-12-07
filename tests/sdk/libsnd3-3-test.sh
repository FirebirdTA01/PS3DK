#!/usr/bin/env bash
# Verify libsnd3 Batch 3 (32 implemented core API symbols: 28 public cellSnd3*
# functions + 4 bounded internal bind/query helpers; plus 3 documented
# unsupported opaque-context compatibility stubs returning ERROR_SYNTH):
#   1. On a host with a C compiler, compiles sdk/libsnd3/*.c with
#      samples/audio/hello-snd3-3/source/main.c and tests/sdk/libsnd3-3-host.c
#      using -DATTRIBUTE_PRXPTR= -Wall -Wextra -Werror and runs both suites.
#   2. When PS3DEV (or --ps3dev) is provided, checks that both ILP32 and LP64
#      libsnd3.a archives define all 35 Batch 3 exported symbols (32 implemented
#      + 3 compatibility stubs) and that C11 + C++17 callers compile cleanly
#      against <cell/snd3.h> with exact public function-pointer signature pins.
#
# usage: libsnd3-3-test.sh [--ps3dev DIR] [--lib32 FILE] [--lib64 FILE] [--include DIR]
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
fail() { echo "libsnd3-3: FAIL: $*"; status=1; }
ok() { echo "libsnd3-3: ok   $*"; }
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
           "$root/samples/audio/hello-snd3-3/source/main.c" \
           -lm -o "$work/host-snd3-3" > "$work/host.log" 2>&1; then
        if out=$("$work/host-snd3-3" 2>&1); then
            echo "$out" | grep -q '^SND3_3_OK checks=' \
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
           "$root/tests/sdk/libsnd3-3-host.c" \
           -lm -o "$work/host-snd3-3-controls" > "$work/host-ctrl.log" 2>&1; then
        if out=$("$work/host-snd3-3-controls" 2>&1); then
            echo "$out" | grep -q '^SND3_3_HOST_OK checks=' \
                && ok "host control run ($out)" \
                || fail "host control run unexpected output: $out"
        else
            fail "host control run failed: $out"
        fi
    else
        fail "host control compile: $(head -n 5 "$work/host-ctrl.log" | tr '\n' ' ')"
    fi
else
    echo "libsnd3-3: SKIP host run (no $host_cc on PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "libsnd3-3: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "libsnd3-3: PASS"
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
_cellSnd3BindSoundData
_cellSnd3GetVoice
_cellSnd3GetVoiceByID
_cellSnd3UnbindSoundData
cellSnd3BindSoundData
cellSnd3Exit
cellSnd3GetVoice
cellSnd3GetVoiceByID
cellSnd3Init
cellSnd3KeyOffByID
cellSnd3KeyOnByTone
cellSnd3Note2Pitch
cellSnd3NoteOff
cellSnd3NoteOn
cellSnd3NoteOnByTone
cellSnd3Pitch2Note
cellSnd3SetEffectType
cellSnd3SetOutputMode
cellSnd3SetSustainHold
cellSnd3Synthesis
cellSnd3SynthesisEx
cellSnd3UnbindSoundData
cellSnd3VoiceAllKeyOff
cellSnd3VoiceGetEnvelope
cellSnd3VoiceGetStatus
cellSnd3VoiceKeyOff
cellSnd3VoiceKeyOnByTone
cellSnd3VoiceNoteOnByTone
cellSnd3VoiceSetPanpot
cellSnd3VoiceSetPanpotEx
cellSnd3VoiceSetPitch
cellSnd3VoiceSetPitchBend
cellSnd3VoiceSetReserveMode
cellSnd3VoiceSetSustainHold
cellSnd3VoiceSetVelocity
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
    [ -z "$missing" ] && ok "$abi archive defines all 35 Batch 3 exported symbols (32 implemented + 3 compatibility stubs)" || fail "$abi missing:$missing"
done

cat > "$work/all.c" <<'EOF'
#include <cell/snd3.h>

/* Pin documented public function signatures across C11/C++17 and ILP32/LP64. */
static int32_t  (*const p_init)(uint32_t, uint32_t, CellSnd3RequestQueueCtx *) __attribute__((unused)) = &cellSnd3Init;
static int32_t  (*const p_exit)(void) __attribute__((unused)) = &cellSnd3Exit;
static int32_t  (*const p_mode)(uint32_t) __attribute__((unused)) = &cellSnd3SetOutputMode;
static int32_t  (*const p_syn)(float *, float *) __attribute__((unused)) = &cellSnd3Synthesis;
static int32_t  (*const p_synx)(float *, float *, float *, float *) __attribute__((unused)) = &cellSnd3SynthesisEx;
static int32_t  (*const p_bind)(CellSnd3DataCtx *, void *, uint32_t) __attribute__((unused)) = &cellSnd3BindSoundData;
static int32_t  (*const p_vpitch)(uint32_t, int32_t) __attribute__((unused)) = &cellSnd3VoiceSetPitch;
static uint32_t (*const p_koffid)(uint32_t) __attribute__((unused)) = &cellSnd3KeyOffByID;
static int32_t  (*const p_getv)(uint32_t, uint32_t, CellSnd3VoiceBitCtx *) __attribute__((unused)) = &cellSnd3GetVoice;
static int32_t  (*const p_getvid)(uint32_t, CellSnd3VoiceBitCtx *) __attribute__((unused)) = &cellSnd3GetVoiceByID;
static uint16_t (*const p_n2p)(uint16_t, uint16_t, uint16_t, int16_t) __attribute__((unused)) = &cellSnd3Note2Pitch;
static uint16_t (*const p_p2n)(uint16_t, uint16_t, uint16_t) __attribute__((unused)) = &cellSnd3Pitch2Note;

static uint8_t hd3_stub[64], bd3_stub[32], q0[64], q1[64];
static float ol[256], or_[256], orl[256], orr[256];

int main(void)
{
    CellSnd3RequestQueueCtx q = { q0, sizeof(q0), q1, sizeof(q1) };
    CellSnd3KeyOnParam kp = { 100, 64, 64, 0 };
    uint32_t list[4], cnt = 0, vbits[4] = { 0, 0, 0, 0 };
    int rc = 0;

    rc |= (int)cellSnd3Note2Pitch(60, 0, 60, 0);
    rc |= (int)cellSnd3Pitch2Note(60, 0, 0x1000);
    rc |= cellSnd3Init(8, 256, &q);
    rc |= cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH);
    rc |= cellSnd3BindSoundData((CellSnd3DataCtx *)(void *)vbits, hd3_stub, 0);
    rc |= _cellSnd3BindSoundData(hd3_stub, sizeof(hd3_stub), bd3_stub, sizeof(bd3_stub));
    rc |= cellSnd3NoteOnByTone(0, 0, 60, 1, &kp);
    rc |= cellSnd3KeyOnByTone(0, 0, 0x1000, 2, &kp);
    rc |= cellSnd3VoiceNoteOnByTone(0, 0, 0, 60, 3, &kp);
    rc |= cellSnd3VoiceKeyOnByTone(0, 1, 0, 0x1000, 4, &kp);
    rc |= cellSnd3NoteOn(0, 0, 0, 60, PS3DK_SND3_OFF, &kp, 5);
    rc |= cellSnd3NoteOff(0, 60, 5);
    rc |= (int)cellSnd3KeyOffByID(1);
    rc |= cellSnd3SetSustainHold(0, PS3DK_SND3_OFF, 5);
    rc |= cellSnd3VoiceSetReserveMode(7, PS3DK_SND3_OFF);
    rc |= cellSnd3VoiceSetSustainHold(0, PS3DK_SND3_OFF);
    rc |= cellSnd3VoiceKeyOff(0);
    rc |= cellSnd3VoiceAllKeyOff();
    rc |= cellSnd3VoiceSetPitch(0, 0);
    rc |= cellSnd3VoiceSetVelocity(0, 100);
    rc |= cellSnd3VoiceSetPanpot(0, 64);
    rc |= cellSnd3VoiceSetPanpotEx(0, 64);
    rc |= cellSnd3VoiceSetPitchBend(0, 8192);
    rc |= cellSnd3VoiceGetEnvelope(0);
    rc |= cellSnd3VoiceGetStatus(0);
    rc |= cellSnd3GetVoice(0, 5, (CellSnd3VoiceBitCtx *)(void *)vbits);
    rc |= cellSnd3GetVoiceByID(5, (CellSnd3VoiceBitCtx *)(void *)vbits);
    rc |= _cellSnd3GetVoice(0, 5, list, 4, &cnt);
    rc |= _cellSnd3GetVoiceByID(5, list, 4, &cnt);
    rc |= cellSnd3SetEffectType(0, 0, 0, 0);
    rc |= cellSnd3Synthesis(ol, or_);
    rc |= cellSnd3SynthesisEx(ol, or_, orl, orr);
    rc |= cellSnd3UnbindSoundData(0);
    rc |= _cellSnd3UnbindSoundData(0);
    rc |= cellSnd3Exit();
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
            ok "$abi $src compiles clean (documented public signatures pinned)"
        else
            fail "$abi $src compile: $(head -n 3 "$work/$abi-$src.log" | tr '\n' ' ')"
        fi
    done
done

[ "$status" -eq 0 ] && echo "libsnd3-3: PASS"
exit "$status"
