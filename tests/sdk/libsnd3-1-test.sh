#!/usr/bin/env bash
# Verify libsnd3 Batch 1 (32 foundation internal symbols):
#   1. On a host with a C compiler (e.g. Linux CI), compiles sdk/libsnd3/*.c
#      and samples/audio/hello-snd3-1/source/main.c with -Wall -Wextra -Werror
#      and runs the 70-check functional suite directly.
#   2. When PS3DEV (or --ps3dev) is provided, checks that both ILP32 and LP64
#      libsnd3.a archives define all 32 symbols and that C11 + C++17 callers
#      compile cleanly against <cell/snd3.h>.
#
# usage: libsnd3-1-test.sh [--ps3dev DIR] [--lib32 FILE] [--lib64 FILE] [--include DIR]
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
fail() { echo "libsnd3-1: FAIL: $*"; status=1; }
ok() { echo "libsnd3-1: ok   $*"; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Part 1: host build & functional run (when a host C compiler is available).
host_cc="${CC:-cc}"
if command -v "$host_cc" > /dev/null 2>&1; then
    if "$host_cc" -std=c11 -O2 -Wall -Wextra -Werror \
           -idirafter "$root/sdk/include" \
           "$root/sdk/libsnd3/sdhd3.c" \
           "$root/sdk/libsnd3/util.c" \
           "$root/sdk/libsnd3/queue.c" \
           "$root/sdk/libsnd3/com.c" \
           "$root/samples/audio/hello-snd3-1/source/main.c" \
           -lm -o "$work/host-snd3-1" > "$work/host.log" 2>&1; then
        if out=$("$work/host-snd3-1" 2>&1); then
            echo "$out" | grep -q '^SND3_1_OK checks=' \
                && ok "host run ($out)" \
                || fail "host run unexpected output: $out"
        else
            fail "host run failed: $out"
        fi
    else
        fail "host compile: $(head -n 5 "$work/host.log" | tr '\n' ' ')"
    fi
else
    echo "libsnd3-1: SKIP host run (no $host_cc on PATH)"
fi

# Part 2: PPU ILP32 + LP64 archive symbols and C11/C++17 compile checks.
if [ -z "$ps3dev" ]; then
    echo "libsnd3-1: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "libsnd3-1: PASS"
    exit "$status"
fi
sdk="${PS3DK:-$ps3dev/ps3dk}"
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
nm="$ps3dev/ppu/bin/powerpc64-ps3-elf-nm"
[ -x "$cc" ] && [ -x "$nm" ] || { fail "no PPU compiler under $ps3dev"; exit 1; }
lib32="${lib32:-$sdk/ppu/lib/libsnd3.a}"
lib64="${lib64:-$sdk/ppu/lib/lp64/libsnd3.a}"

symbols="
_cellSnd3Sdhd3GetVersion
_cellSnd3Sdhd3GetProgramParam
_cellSnd3Sdhd3GetToneParam
_cellSnd3Sdhd3GetVagParam
_cellSnd3N2pNote2Pitch
_cellSnd3N2pPitch2Note
_cellSnd3CalcAddPitch
_cellSnd3SetExpVel
_cellSnd3GetExpVel
_cellSnd3Memcpy
_cellSnd3QueBindRequestQue
_cellSnd3QueUnbindRequestQue
_cellSnd3QueChangeActiveQue
_cellSnd3QueAddQue
_cellSnd3QueReadQue
_cellSnd3QueCheckQue
_cellSnd3ComInit
_cellSnd3ComExit
_cellSnd3ComSetVoice
_cellSnd3ComSetADSR
_cellSnd3ComSetPitch
_cellSnd3ComSetVolume
_cellSnd3ComSetVolumeEx
_cellSnd3ComSetKeyOn
_cellSnd3ComSetKeyOff
_cellSnd3ComSetNoise
_cellSnd3ComGetEnvelope
_cellSnd3ComGetEndFlag
_cellSnd3ComSetEffectType
_cellSnd3ComSetEffectVolume
_cellSnd3ComSetEffectVolumeEx
_cellSnd3ComSynth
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
    [ -z "$missing" ] && ok "$abi archive defines all 32 symbols" || fail "$abi missing:$missing"
done

cat > "$work/all.c" <<'EOF'
#include <cell/snd3.h>

static uint8_t q0[32], q1[32];
static float ol[256], or_[256], orl[256], orr[256];

int main(void)
{
    uint32_t ver = 0, cmd = 0, osz = 0, ef = 0;
    uint16_t p = 0, p2 = 0, n = 0, f = 0, env = 0;
    const CellHd3ProgramParamCtx *pg = 0;
    const CellHd3ToneParamCtx *tn = 0;
    const CellHd3VagParamCtx *va = 0;
    CellSnd3RequestQueueCtx q = { q0, sizeof(q0), q1, sizeof(q1) };
    int rc = 0;

    rc |= _cellSnd3Sdhd3GetVersion(q0, &ver);
    rc |= _cellSnd3Sdhd3GetProgramParam(q0, 0, &pg);
    rc |= _cellSnd3Sdhd3GetToneParam(q0, 0, &tn);
    rc |= _cellSnd3Sdhd3GetVagParam(q0, 0, &va);

    rc |= _cellSnd3N2pNote2Pitch(60, 0, 60, 0, &p);
    rc |= _cellSnd3N2pPitch2Note(60, 0, 0x1000, &n, &f);
    rc |= _cellSnd3CalcAddPitch(p, 0, &p2);
    rc |= _cellSnd3SetExpVel(1);
    rc |= (int)_cellSnd3GetExpVel(64);
    (void)_cellSnd3Memcpy(q0, q1, 4);

    rc |= _cellSnd3QueBindRequestQue(&q);
    rc |= _cellSnd3QueAddQue(1, q0, 4);
    rc |= _cellSnd3QueChangeActiveQue();
    rc |= (int)_cellSnd3QueCheckQue();
    rc |= _cellSnd3QueReadQue(&cmd, q1, 4, &osz);
    rc |= _cellSnd3QueUnbindRequestQue();

    rc |= _cellSnd3ComInit(4, 256);
    rc |= _cellSnd3ComSetVoice(0, q0, 16, 48000);
    rc |= _cellSnd3ComSetADSR(0, 0, 0);
    rc |= _cellSnd3ComSetPitch(0, 0x1000);
    rc |= _cellSnd3ComSetVolume(0, 0x3fff, 0x3fff);
    rc |= _cellSnd3ComSetVolumeEx(0, 0x3fff, 0x3fff, 0, 0);
    rc |= _cellSnd3ComSetNoise(0, 0, 0);
    rc |= _cellSnd3ComSetKeyOn(0);
    rc |= _cellSnd3ComGetEnvelope(0, &env);
    rc |= _cellSnd3ComGetEndFlag(0, &ef);
    rc |= _cellSnd3ComSetEffectType(0, 0, 0);
    rc |= _cellSnd3ComSetEffectVolume(0, 0);
    rc |= _cellSnd3ComSetEffectVolumeEx(0, 0, 0, 0);
    rc |= _cellSnd3ComSynth(ol, or_, orl, orr, 256);
    rc |= _cellSnd3ComSetKeyOff(0);
    rc |= _cellSnd3ComExit();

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

[ "$status" -eq 0 ] && echo "libsnd3-1: PASS"
exit "$status"
