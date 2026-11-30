#!/usr/bin/env bash
# gcm-auto-observe-test.sh — the profiler's report-write observation reaches
# the link-time report writers, and the profiled archive is built from the
# objects that carry it.
#
#   invariant  every libgcm_cmd source that uses the PS3TC_PROF_AUTO hooks
#              (PS3TC_GCM_REPORT_OBSERVED, ps3dk_prof__auto_*) is listed in the
#              Makefile's AUTO_REPLACED, so the profiled archive gets a copy
#              built with AUTO_FLAGS; a planted omission must be reported.
#   host       with -DPS3TC_PROF_AUTO, cellGcmSetTimeStamp (safe) and
#              cellGcmSetTimeStampUnsafe (gcm_state_link.c) each report one
#              write of kind 1 at their index, and emit the same 2 words;
#              without it, gcm_state_link.o references no ps3dk_prof__ symbol.
#   ppu        (with PS3DEV or --ps3dev) the same with/without check on the
#              PPU object in both ABIs; with --lib DIR, libgcm_cmd_prof_auto.a
#              (ILP32 and lp64/) has a gcm_state_link.o that references
#              ps3dk_prof__auto_resource_write.
# usage: gcm-auto-observe-test.sh [--ps3dev DIR] [--lib DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; lib=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --lib) lib="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--lib DIR]" >&2; exit 2 ;;
    esac
done
CC=${CC:-cc}
status=0
ok() { echo "gcm-auto-observe: ok   $*"; }
fail() { echo "gcm-auto-observe: FAIL $*"; status=1; }
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
src="$root/sdk/libgcm_cmd/src"

# ---- invariant ------------------------------------------------------------------
check_invariant() {   # MAKEFILE -> prints the sources missing from AUTO_REPLACED
    local mk=$1 replaced
    replaced=" $(sed -n 's/^AUTO_REPLACED *:= *//p' "$mk" | tr -d '\r') "
    for f in "$src"/*.c "$src"/rsx_legacy/*.c "$src"/rsx_legacy/*.h; do
        grep -qE 'PS3TC_GCM_REPORT_OBSERVED|ps3dk_prof__auto_|PS3TC_PROF_AUTO' "$f" || continue
        local base; base=$(basename "$f"); base=${base%.*}
        case "$f" in
            */rsx_legacy/*.h) continue ;;   # included by rsx_legacy/*.c, covered with them
            */rsx_legacy/*) base="rsx_legacy_$base" ;;
        esac
        case "$replaced" in *" $base "*) ;; *) echo "$base" ;; esac
    done
}
missing=$(check_invariant "$root/sdk/libgcm_cmd/Makefile")
[ -z "$missing" ] && ok "invariant: every hook user is in AUTO_REPLACED" || fail "invariant: not in AUTO_REPLACED: $missing"
sed 's/^\(AUTO_REPLACED *:=.*\) gcm_state_link\(.*\)$/\1\2/' "$root/sdk/libgcm_cmd/Makefile" > "$work/Makefile.planted"
cmp -s "$work/Makefile.planted" "$root/sdk/libgcm_cmd/Makefile" && fail "invariant control: the planted edit changed nothing"
case " $(check_invariant "$work/Makefile.planted") " in
    *" gcm_state_link "*) ok "invariant control: a dropped gcm_state_link is reported" ;;
    *) fail "invariant control: a dropped gcm_state_link was not reported" ;;
esac

# ---- host -------------------------------------------------------------------------
cat > "$work/probe.c" <<'EOF'
#include <stdint.h>
#include <stdio.h>
#include <ppu-types.h>
#include <cell/gcm.h>
static unsigned n_obs, last_kind, last_index;
void ps3dk_prof__auto_resource_write(struct _gcmCtxData *c, uint32_t kind, uint32_t index)
{ (void)c; n_obs++; last_kind = kind; last_index = index; }
void ps3dk_prof__fifo_account_check_context(void *c) { (void)c; }
static uint32_t ring[8];
static int run(int unsafe)
{
    CellGcmContextData c;
    for (unsigned i = 0; i < 8; i++) ring[i] = 0xccccccccu;
    c.begin = c.current = ring; c.end = ring + 8; c.callback = NULL;
    n_obs = 0;
    if (unsafe) cellGcmSetTimeStampUnsafe(&c, 7); else cellGcmSetTimeStamp(&c, 7);
    int words = c.current - ring == 2 && ring[0] == ((1u << 18) | 0x1800u) && ring[1] == ((1u << 24) | 0x70u);
    int ok = words && n_obs == 1 && last_kind == 1 && last_index == 7;
    printf("%s %s: observed %u, words %s\n", ok ? "ok  " : "FAIL", unsafe ? "SetTimeStampUnsafe" : "SetTimeStamp", n_obs, words ? "ok" : "wrong");
    return ok;
}
int main(void) { int a = run(0), b = run(1); return a && b ? 0 : 1; }
EOF
if command -v "$CC" >/dev/null 2>&1; then
    inc=(-I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
    if "$CC" -std=gnu11 -O2 -w -DATTRIBUTE_PRXPTR= -DPS3TC_PROF_AUTO=1 "${inc[@]}" -c "$src/gcm_state_link.c" -o "$work/link-auto.o" \
       && "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -DATTRIBUTE_PRXPTR= -DPS3TC_PROF_AUTO=1 "${inc[@]}" -c "$work/probe.c" -o "$work/probe.o" \
       && "$CC" "$work/probe.o" "$work/link-auto.o" -o "$work/probe"; then
        "$work/probe" > "$work/probe.log" 2>&1; rc=$?
        sed 's/^/    /' "$work/probe.log"
        [ $rc -eq 0 ] && ok "host: safe and Unsafe time stamps each observed once (PS3TC_PROF_AUTO)" || fail "host: observation (see above)"
    else
        fail "host: PS3TC_PROF_AUTO probe did not build"
    fi
    if "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -DATTRIBUTE_PRXPTR= "${inc[@]}" -c "$src/gcm_state_link.c" -o "$work/link.o"; then
        nm "$work/link.o" | grep -q 'ps3dk_prof__' && fail "host: ordinary gcm_state_link.o references the profiler" \
            || ok "host: ordinary gcm_state_link.o references no ps3dk_prof__ symbol"
    else
        fail "host: ordinary gcm_state_link.o did not build"
    fi
else
    echo "gcm-auto-observe: SKIP host rows (no host C compiler $CC)"
fi

# ---- ppu --------------------------------------------------------------------------
if [ -n "$ps3dev" ]; then
    bin="$ps3dev/ppu/bin/powerpc64-ps3-elf"
    gcc="$bin-gcc"; [ -x "$gcc" ] || gcc="$bin-gcc.exe"
    nm_="$bin-nm"; [ -x "$nm_" ] || nm_="$bin-nm.exe"
    inc=(-I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
    for abi in "" -mlp64; do
        tag=${abi:-ilp32}
        "$gcc" $abi -std=gnu11 -O2 -w -DPS3TC_FIFO_OBSERVE=1 -DPS3TC_PROF_AUTO=1 "${inc[@]}" -c "$src/gcm_state_link.c" -o "$work/ppu-auto-$tag.o" \
            && "$nm_" "$work/ppu-auto-$tag.o" | grep -q ' U ps3dk_prof__auto_resource_write' \
            && ok "ppu $tag: AUTO gcm_state_link.o calls ps3dk_prof__auto_resource_write" \
            || fail "ppu $tag: AUTO gcm_state_link.o does not call the observer"
        "$gcc" $abi -std=gnu11 -O2 -Wall -Wextra -Werror "${inc[@]}" -c "$src/gcm_state_link.c" -o "$work/ppu-$tag.o" \
            && ! "$nm_" "$work/ppu-$tag.o" | grep -q 'ps3dk_prof__' \
            && ok "ppu $tag: ordinary gcm_state_link.o references no ps3dk_prof__ symbol" \
            || fail "ppu $tag: ordinary gcm_state_link.o"
    done
    if [ -n "$lib" ]; then
        for a in "$lib/libgcm_cmd_prof_auto.a" "$lib/lp64/libgcm_cmd_prof_auto.a"; do
            if [ ! -f "$a" ]; then fail "archive $a: missing"; continue; fi
            "$nm_" -A "$a" 2>/dev/null | grep 'gcm_state_link.o:' | grep -q ' U ps3dk_prof__auto_resource_write' \
                && ok "archive $a: gcm_state_link.o calls the observer" \
                || fail "archive $a: gcm_state_link.o does not call the observer (built without AUTO_FLAGS?)"
        done
    fi
else
    echo "gcm-auto-observe: SKIP ppu rows (set PS3DEV or --ps3dev)"
fi

[ $status -eq 0 ] && echo "gcm-auto-observe-test: PASS" || echo "gcm-auto-observe-test: FAIL"
exit $status
