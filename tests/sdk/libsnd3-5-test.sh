#!/usr/bin/env bash
# Verify libsnd3 Batch 5 (52 remaining symbols: 18 implemented public
# cellSnd3SMF* functions + 1 documented unsupported cellSnd3SMFBind stub +
# 20 internal _cellSnd3SMF* wrappers + 13 internal _cellSnd3* core wrappers,
# completing all 179 exported symbols of libsnd3.a):
#   1. On a host with a C compiler, compiles all 7 sdk/libsnd3/*.c files with
#      samples/audio/hello-snd3-5/source/main.c and tests/sdk/libsnd3-5-host.c
#      using -DATTRIBUTE_PRXPTR= -Wall -Wextra -Werror and runs both suites.
#   2. When PS3DEV (or --ps3dev) is provided, checks that both ILP32 and LP64
#      libsnd3.a archives define all 52 Batch 5 exported symbols and that
#      C11 + C++17 callers compile cleanly against <cell/snd3.h> with exact
#      documented public cellSnd3SMF* function-pointer signature pins.
#
# usage: libsnd3-5-test.sh [--ps3dev DIR] [--lib32 FILE] [--lib64 FILE] [--include DIR]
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
fail() { echo "libsnd3-5: FAIL: $*"; status=1; }
ok() { echo "libsnd3-5: ok   $*"; }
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
           "$root/samples/audio/hello-snd3-5/source/main.c" \
           -lm -o "$work/host-snd3-5" > "$work/host.log" 2>&1; then
        if out=$("$work/host-snd3-5" 2>&1); then
            echo "$out" | grep -q '^SND3_5_OK checks=' \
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
           "$root/tests/sdk/libsnd3-5-host.c" \
           -lm -o "$work/host-snd3-5-controls" > "$work/host-ctrl.log" 2>&1; then
        if command -v timeout > /dev/null 2>&1; then
            out=$(timeout 10 "$work/host-snd3-5-controls" 2>&1)
            rc=$?
        else
            out=$("$work/host-snd3-5-controls" 2>&1)
            rc=$?
        fi
        if [ "$rc" -eq 0 ]; then
            echo "$out" | grep -q '^SND3_5_HOST_OK checks=' \
                && ok "host control run ($out)" \
                || fail "host control run unexpected output: $out"
        else
            fail "host control run failed: $out"
        fi
    else
        fail "host control compile: $(head -n 5 "$work/host-ctrl.log" | tr '\n' ' ')"
    fi
    # Mutant: a queued SMF dispatch error returned at once (mid-drain) must be
    # caught by the check that a command queued after it still applies.
    sed 's/^            smf_err = rc;$/            return rc;/' "$root/sdk/libsnd3/core.c" > "$work/core-mut.c"
    if cmp -s "$root/sdk/libsnd3/core.c" "$work/core-mut.c"; then
        fail "mutant early-return: anchor not found in core.c"
    elif "$host_cc" -std=c11 -O2 -Wall -Wextra -Werror -DATTRIBUTE_PRXPTR= \
           -idirafter "$root/sdk/include" -I"$root/sdk/libsnd3" \
           "$root/sdk/libsnd3/sdhd3.c" "$root/sdk/libsnd3/util.c" \
           "$root/sdk/libsnd3/queue.c" "$root/sdk/libsnd3/com.c" \
           "$root/sdk/libsnd3/voice.c" "$work/core-mut.c" \
           "$root/sdk/libsnd3/smf.c" "$root/tests/sdk/libsnd3-5-host.c" \
           -lm -o "$work/host-snd3-5-mut" > "$work/host-mut.log" 2>&1; then
        mrc=0; mout=$("$work/host-snd3-5-mut" 2>&1) || mrc=$?
        if [ "$mrc" -eq 1 ] && echo "$mout" | grep -q 'FAIL .*command queued after the failing Play still applied'; then
            ok "mutant early-return caught (exit 1)"
        else
            fail "mutant early-return not caught (rc $mrc)"
        fi
    else
        fail "mutant early-return compile: $(head -n 5 "$work/host-mut.log" | tr '\n' ' ')"
    fi
    # Mutant: the SMF generation counter restarting with the SMF core state
    # must be caught by the stale-command check after _cellSnd3SmfInit.
    sed 's/^\(    memset(&g_smf, 0, sizeof(g_smf));\)$/\1 g_smf_next_gen = 0;/' "$root/sdk/libsnd3/smf.c" > "$work/smf-mut.c"
    if cmp -s "$root/sdk/libsnd3/smf.c" "$work/smf-mut.c"; then
        fail "mutant gen-reset: anchor not found in smf.c"
    elif "$host_cc" -std=c11 -O2 -Wall -Wextra -Werror -DATTRIBUTE_PRXPTR= \
           -idirafter "$root/sdk/include" -I"$root/sdk/libsnd3" \
           "$root/sdk/libsnd3/sdhd3.c" "$root/sdk/libsnd3/util.c" \
           "$root/sdk/libsnd3/queue.c" "$root/sdk/libsnd3/com.c" \
           "$root/sdk/libsnd3/voice.c" "$root/sdk/libsnd3/core.c" \
           "$work/smf-mut.c" "$root/tests/sdk/libsnd3-5-host.c" \
           -lm -o "$work/host-snd3-5-mut2" > "$work/host-mut2.log" 2>&1; then
        mrc=0; mout=$("$work/host-snd3-5-mut2" 2>&1) || mrc=$?
        if [ "$mrc" -eq 1 ] && echo "$mout" | grep -q 'FAIL .*stale Play and SetVel skipped after SMF re-init'; then
            ok "mutant gen-reset caught (exit 1)"
        else
            fail "mutant gen-reset not caught (rc $mrc)"
        fi
    else
        fail "mutant gen-reset compile: $(head -n 5 "$work/host-mut2.log" | tr '\n' ' ')"
    fi
else
    echo "libsnd3-5: SKIP host run (no $host_cc on PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "libsnd3-5: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ "$status" -eq 0 ] && echo "libsnd3-5: PASS"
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
_cellSnd3Exit
_cellSnd3Init
_cellSnd3KeyOffByID
_cellSnd3KeyOnByTone
_cellSnd3Note2Pitch
_cellSnd3NoteOff
_cellSnd3NoteOn
_cellSnd3NoteOnByTone
_cellSnd3Pitch2Note
_cellSnd3SMFAddTempo
_cellSnd3SMFBind
_cellSnd3SMFGetKeyOnID
_cellSnd3SMFGetPlayChannel
_cellSnd3SMFGetPlayPanpot
_cellSnd3SMFGetPlayPanpotEx
_cellSnd3SMFGetPlayStatus
_cellSnd3SMFGetPlayVelocity
_cellSnd3SMFGetTempo
_cellSnd3SMFPause
_cellSnd3SMFPlay
_cellSnd3SMFPlayEx
_cellSnd3SMFResume
_cellSnd3SMFSetPlayChannel
_cellSnd3SMFSetPlayPanpot
_cellSnd3SMFSetPlayPanpotEx
_cellSnd3SMFSetPlayPitch
_cellSnd3SMFSetPlayVelocity
_cellSnd3SMFStop
_cellSnd3SMFUnbind
_cellSnd3SetEffectType
_cellSnd3SetOutputMode
_cellSnd3SetSustainHold
_cellSnd3Synthesis
cellSnd3SMFAddTempo
cellSnd3SMFBind
cellSnd3SMFGetKeyOnID
cellSnd3SMFGetPlayChannel
cellSnd3SMFGetPlayPanpot
cellSnd3SMFGetPlayPanpotEx
cellSnd3SMFGetPlayStatus
cellSnd3SMFGetPlayVelocity
cellSnd3SMFGetTempo
cellSnd3SMFPause
cellSnd3SMFPlay
cellSnd3SMFPlayEx
cellSnd3SMFResume
cellSnd3SMFSetPlayChannel
cellSnd3SMFSetPlayPanpot
cellSnd3SMFSetPlayPanpotEx
cellSnd3SMFSetPlayVelocity
cellSnd3SMFStop
cellSnd3SMFUnbind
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
    [ -z "$missing" ] && ok "$abi archive defines all 52 Batch 5 exported symbols (51 implemented + 1 compatibility stub)" || fail "$abi missing:$missing"
done

cat > "$work/all.c" <<'EOF'
#include <cell/snd3.h>

/* Pin all 19 documented public cellSnd3SMF* signatures across C11/C++17 & ILP32/LP64. */
static int32_t (*const p_bind)(CellSnd3SmfCtx *, void *, uint32_t) __attribute__((unused)) = &cellSnd3SMFBind;
static int32_t (*const p_unbind)(uint32_t) __attribute__((unused)) = &cellSnd3SMFUnbind;
static int32_t (*const p_play)(uint32_t, uint32_t, uint32_t, uint32_t) __attribute__((unused)) = &cellSnd3SMFPlay;
static int32_t (*const p_playex)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) __attribute__((unused)) = &cellSnd3SMFPlayEx;
static int32_t (*const p_pause)(uint32_t) __attribute__((unused)) = &cellSnd3SMFPause;
static int32_t (*const p_resume)(uint32_t) __attribute__((unused)) = &cellSnd3SMFResume;
static int32_t (*const p_stop)(uint32_t) __attribute__((unused)) = &cellSnd3SMFStop;
static int32_t (*const p_atempo)(uint32_t, int32_t) __attribute__((unused)) = &cellSnd3SMFAddTempo;
static int32_t (*const p_gtempo)(uint32_t) __attribute__((unused)) = &cellSnd3SMFGetTempo;
static int32_t (*const p_svel)(uint32_t, uint32_t) __attribute__((unused)) = &cellSnd3SMFSetPlayVelocity;
static int32_t (*const p_gvel)(uint32_t) __attribute__((unused)) = &cellSnd3SMFGetPlayVelocity;
static int32_t (*const p_span)(uint32_t, uint32_t) __attribute__((unused)) = &cellSnd3SMFSetPlayPanpot;
static int32_t (*const p_gpan)(uint32_t) __attribute__((unused)) = &cellSnd3SMFGetPlayPanpot;
static int32_t (*const p_spanx)(uint32_t, uint32_t) __attribute__((unused)) = &cellSnd3SMFSetPlayPanpotEx;
static int32_t (*const p_gpanx)(uint32_t) __attribute__((unused)) = &cellSnd3SMFGetPlayPanpotEx;
static int32_t (*const p_gstat)(uint32_t) __attribute__((unused)) = &cellSnd3SMFGetPlayStatus;
static int32_t (*const p_sch)(uint32_t, uint32_t) __attribute__((unused)) = &cellSnd3SMFSetPlayChannel;
static int32_t (*const p_gch)(uint32_t, uint32_t *) __attribute__((unused)) = &cellSnd3SMFGetPlayChannel;
static int32_t (*const p_gkid)(uint32_t, uint32_t, uint32_t *) __attribute__((unused)) = &cellSnd3SMFGetKeyOnID;

static uint8_t smf_stub[32], ctx_stub[16];
static float ol[256], or_[256], orl[256], orr[256];

int main(void)
{
    CellSnd3KeyOnParam kp = { 100, 64, 64, 0 };
    uint32_t bits = 0, key = 0;
    int rc = 0;

    rc |= (int)_cellSnd3Note2Pitch(60, 0, 60, 0);
    rc |= (int)_cellSnd3Pitch2Note(60, 0, 0x1000);
    rc |= _cellSnd3Init(8, 256, (CellSnd3RequestQueueCtx *)0);
    rc |= _cellSnd3SetOutputMode(PS3DK_SND3_OUTPUT_2CH);
    rc |= _cellSnd3SetEffectType(0, 0, 0, 0);
    rc |= _cellSnd3NoteOnByTone(0, 0, 60, 1, &kp);
    rc |= _cellSnd3KeyOnByTone(0, 0, 0x1000, 2, &kp);
    rc |= _cellSnd3NoteOn(0, 0, 0, 60, 0, &kp, 3);
    rc |= _cellSnd3NoteOff(0, 60, 3);
    rc |= (int)_cellSnd3KeyOffByID(1);
    rc |= _cellSnd3SetSustainHold(0, 0, 3);
    rc |= _cellSnd3Synthesis(ol, or_, orl, orr);

    rc |= cellSnd3SMFBind((CellSnd3SmfCtx *)(void *)ctx_stub, smf_stub, 0);
    rc |= _cellSnd3SMFBind(smf_stub, sizeof(smf_stub), 0);
    rc |= cellSnd3SMFPlay(0, 120, 64, 1);
    rc |= cellSnd3SMFPlayEx(0, 120, 64, 64, 1);
    rc |= cellSnd3SMFPause(0);
    rc |= cellSnd3SMFResume(0);
    rc |= cellSnd3SMFStop(0);
    rc |= cellSnd3SMFAddTempo(0, 0);
    rc |= cellSnd3SMFGetTempo(0);
    rc |= cellSnd3SMFSetPlayVelocity(0, 100);
    rc |= cellSnd3SMFGetPlayVelocity(0);
    rc |= cellSnd3SMFSetPlayPanpot(0, 64);
    rc |= cellSnd3SMFGetPlayPanpot(0);
    rc |= cellSnd3SMFSetPlayPanpotEx(0, 64);
    rc |= cellSnd3SMFGetPlayPanpotEx(0);
    rc |= cellSnd3SMFGetPlayStatus(0);
    rc |= cellSnd3SMFSetPlayChannel(0, 0xffffu);
    rc |= cellSnd3SMFGetPlayChannel(0, &bits);
    rc |= cellSnd3SMFGetKeyOnID(0, 0, &key);
    rc |= cellSnd3SMFUnbind(0);

    rc |= _cellSnd3SMFPlay(0, 120, 64, 1);
    rc |= _cellSnd3SMFPlayEx(0, 120, 64, 64, 1);
    rc |= _cellSnd3SMFPause(0);
    rc |= _cellSnd3SMFResume(0);
    rc |= _cellSnd3SMFStop(0);
    rc |= _cellSnd3SMFAddTempo(0, 0);
    rc |= _cellSnd3SMFGetTempo(0);
    rc |= _cellSnd3SMFSetPlayVelocity(0, 100);
    rc |= _cellSnd3SMFGetPlayVelocity(0);
    rc |= _cellSnd3SMFSetPlayPanpot(0, 64);
    rc |= _cellSnd3SMFGetPlayPanpot(0);
    rc |= _cellSnd3SMFSetPlayPanpotEx(0, 64);
    rc |= _cellSnd3SMFGetPlayPanpotEx(0);
    rc |= _cellSnd3SMFSetPlayPitch(0, 0);
    rc |= _cellSnd3SMFGetPlayStatus(0);
    rc |= _cellSnd3SMFSetPlayChannel(0, 0xffffu);
    rc |= _cellSnd3SMFGetPlayChannel(0, &bits);
    rc |= _cellSnd3SMFGetKeyOnID(0, 0, &key);
    rc |= _cellSnd3SMFUnbind(0);
    rc |= _cellSnd3Exit();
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
            ok "$abi $src compiles clean (all 19 public SMF signatures pinned)"
        else
            fail "$abi $src compile: $(head -n 3 "$work/$abi-$src.log" | tr '\n' ' ')"
        fi
    done
done

[ "$status" -eq 0 ] && echo "libsnd3-5: PASS"
exit "$status"
