#!/usr/bin/env bash
# Verify libsnd3 Batch 1 (32 foundation internal symbols):
#   1. On a host with a C compiler (e.g. Linux CI), compiles sdk/libsnd3/*.c
#      with samples/audio/hello-snd3-1/source/main.c and tests/sdk/libsnd3-1-host.c
#      using -DATTRIBUTE_PRXPTR= -Wall -Wextra -Werror and runs both suites.
#   2. When PS3DEV (or --ps3dev) is provided, checks that both ILP32 and LP64
#      libsnd3.a archives define all 32 symbols, that C11 + C++17 callers
#      compile cleanly against <cell/snd3.h> with fixed 16-byte
#      CellSnd3RequestQueueCtx layout asserts, and that removing
#      ATTRIBUTE_PRXPTR from CellSnd3RequestQueueCtx fails under -mlp64.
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

# Part 1: host build & functional + fault-control runs (when a host C compiler is available).
host_cc="${CC:-cc}"
if command -v "$host_cc" > /dev/null 2>&1; then
    if "$host_cc" -std=c11 -O2 -Wall -Wextra -Werror \
           -DATTRIBUTE_PRXPTR= \
           -idirafter "$root/sdk/include" \
           "$root/sdk/libsnd3/sdhd3.c" \
           "$root/sdk/libsnd3/util.c" \
           "$root/sdk/libsnd3/queue.c" \
           "$root/sdk/libsnd3/com.c" \
           "$root/samples/audio/hello-snd3-1/source/main.c" \
           -lm -o "$work/host-snd3-1" > "$work/host.log" 2>&1; then
        if out=$("$work/host-snd3-1" 2>&1); then
            echo "$out" | grep -q '^SND3_1_OK checks=' \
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
           "$root/tests/sdk/libsnd3-1-host.c" \
           -o "$work/host-snd3-1-controls" > "$work/host-ctrl.log" 2>&1; then
        if out=$("$work/host-snd3-1-controls" 2>&1); then
            echo "$out" | grep -q '^SND3_1_HOST_OK checks=' \
                && ok "host control run ($out)" \
                || fail "host control run unexpected output: $out"
        else
            fail "host control run failed: $out"
        fi
    else
        fail "host control compile: $(head -n 5 "$work/host-ctrl.log" | tr '\n' ' ')"
    fi
else
    echo "libsnd3-1: SKIP host run (no $host_cc on PATH)"
fi

# Part 2: PPU ILP32 + LP64 archive symbols, ABI layout pins, and C11/C++17 compile checks.
if [ -z "$ps3dev" ]; then
    echo "libsnd3-1: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "libsnd3-1: PASS"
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
#include <stddef.h>
#include <cell/snd3.h>

#ifdef __cplusplus
#define SND3_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define SND3_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

SND3_ASSERT(sizeof(CellSnd3RequestQueueCtx) == 16, "CellSnd3RequestQueueCtx size 16");
SND3_ASSERT(sizeof(((CellSnd3RequestQueueCtx *)0)->frontQueue) == 4, "frontQueue 32-bit");
SND3_ASSERT(sizeof(((CellSnd3RequestQueueCtx *)0)->rearQueue) == 4, "rearQueue 32-bit");
SND3_ASSERT(offsetof(CellSnd3RequestQueueCtx, frontQueue) == 0, "frontQueue offset 0");
SND3_ASSERT(offsetof(CellSnd3RequestQueueCtx, frontQueueSize) == 4, "frontQueueSize offset 4");
SND3_ASSERT(offsetof(CellSnd3RequestQueueCtx, rearQueue) == 8, "rearQueue offset 8");
SND3_ASSERT(offsetof(CellSnd3RequestQueueCtx, rearQueueSize) == 12, "rearQueueSize offset 12");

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

    rc |= _cellSnd3Sdhd3GetVersion(q0, sizeof(q0), &ver);
    rc |= _cellSnd3Sdhd3GetProgramParam(q0, sizeof(q0), 0, &pg);
    rc |= _cellSnd3Sdhd3GetToneParam(q0, sizeof(q0), 0, &tn);
    rc |= _cellSnd3Sdhd3GetVagParam(q0, sizeof(q0), 0, &va);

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
hdr_root="$sdk/ppu/include"
if [ -n "$inc_override" ]; then
    inc_flags="-I$inc_override $inc_flags"
    hdr_root="$inc_override"
fi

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
            ok "$abi $src compiles clean (16-byte RequestQueueCtx pinned)"
        else
            fail "$abi $src compile: $(head -n 3 "$work/$abi-$src.log" | tr '\n' ' ')"
        fi
    done
done

# Self-check mutant: stripping ATTRIBUTE_PRXPTR from frontQueue must fail LP64 layout assert.
mkdir -p "$work/ov/cell"
sed 's/\*frontQueue ATTRIBUTE_PRXPTR;/*frontQueue;/' \
    "$hdr_root/cell/snd3.h" > "$work/ov/cell/snd3.h"
if cmp -s "$hdr_root/cell/snd3.h" "$work/ov/cell/snd3.h"; then
    fail "self-check could not strip ATTRIBUTE_PRXPTR from frontQueue"
elif "$cc" -mlp64 -std=c11 -I"$work/ov" $inc_flags \
        -c "$work/all.c" -o "$work/bad.o" > "$work/mut.log" 2>&1; then
    fail "self-check: plain frontQueue pointer under -mlp64 was not caught"
elif grep -qF "CellSnd3RequestQueueCtx" "$work/mut.log"; then
    ok "self-check: plain frontQueue pointer under -mlp64 is caught"
else
    fail "self-check failed for wrong reason: $(head -n 3 "$work/mut.log" | tr '\n' ' ')"
fi

[ "$status" -eq 0 ] && echo "libsnd3-1: PASS"
exit "$status"
