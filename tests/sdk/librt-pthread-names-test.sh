#!/usr/bin/env bash
# librt's POSIX threads under their reserved names (runtime/lv2/librt/pthread_names.h), in both ABIs:
#   - every public name is a weak alias of the function __ps3_NAME
#   - libnet and the profiler runtime reach librt by the reserved names only
#   - a program with a small pthread set of its own links, keeps its own functions, and libnet keeps librt's
# Usage: librt-pthread-names-test.sh [--ps3dev DIR]
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
ps3dev=${PS3DEV:-$root/stage/ps3dev}
while (($#)); do
    case $1 in
        --ps3dev) ps3dev=$2; shift 2 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
export PS3DEV=$ps3dev PS3DK=${PS3DK:-$ps3dev/ps3dk}
tool=$ps3dev/ppu/bin/powerpc64-ps3-elf
[[ -x ${tool}-gcc ]] || { echo "librt-pthread-names-test: SKIP, no PPU compiler in $ps3dev"; exit 0; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
fail=0
row() {  # row NAME STATUS [DETAIL]
    if [[ $2 == 0 ]]; then echo "librt-pthread-names: ok   $1"
    else echo "librt-pthread-names: FAIL $1${3:+ ($3)}"; fail=1; fi
}

librt=$root/runtime/lv2/librt
cat > "$work/own.c" <<'C'
/* A program's own mutex: its first word is a pointer, as a PSL1GHT port may have it. */
struct own_mutex { struct own_mutex *self; int held; };
int pthread_mutex_lock(struct own_mutex *m) { return m->self->held++; }
int pthread_mutex_unlock(struct own_mutex *m) { return --m->self->held; }
int pthread_create(void *t, const void *a, void *(*f)(void *), void *p) { (void)t; (void)a; return f(p) == 0; }
int pthread_attr_setschedpolicy(void *a, int policy) { (void)a; return policy; }
extern int sched_get_priority_min(int);
extern int netHoldForTest(void);
int main(void)
{
    static struct own_mutex m = { &m, 0 };
    return pthread_mutex_lock(&m) + pthread_mutex_unlock(&m) + netHoldForTest()
        + pthread_attr_setschedpolicy(0, 0) + sched_get_priority_min(0);
}
C
cat > "$work/hold.c" <<'C'
#include "pthread_names.h"
#include <pthread.h>
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
int netHoldForTest(void) { int rc = pthread_mutex_lock(&lock); pthread_mutex_unlock(&lock); return rc; }
C

for abi in ilp32 lp64; do
    flag=; [[ $abi == lp64 ]] && flag=-mlp64
    d=$work/$abi; mkdir "$d"
    cc=("$tool-gcc" $flag -mcpu=cell -O2 -I"$librt" -I"$root/sdk/include" -I"$PS3DK/ppu/include")
    "${cc[@]}" -fexceptions -Wno-pointer-to-int-cast -c "$librt/pthread.c" -o "$d/pthread.o"

    "${cc[@]}" -c "$librt/pthread_sched.c" -o "$d/pthread_sched.o"

    "$tool-nm" "$d/pthread.o" "$d/pthread_sched.o" | awk 'NF == 3 && $2 != "U" && $3 !~ /^\./' > "$d/names"
    bad=$(awk '
        $3 ~ /^__ps3__?(pthread|sched)_/ { real[substr($3, 7)] = $1; if ($2 !~ /[TD]/) print $3 " is " $2 }
        $3 ~ /^_?(pthread|sched)_/       { pub[$3] = $1; if ($2 !~ /[VW]/) print $3 " is " $2 }
        END { for (n in real) { ++count; if (pub[n] != real[n]) print n " is no alias" }
              for (n in pub) if (!(n in real)) print n " has no reserved name"
              if (count < 81) print "only " count " names" }' "$d/names" | head -3 | tr '\n' ' ')
    if [[ -z $bad ]]; then ok=0; else ok=1; fi; row "$abi: each public name is a weak alias of the reserved one" $ok "$bad"

    "${cc[@]}" -c "$root/sdk/libnet/src/net_hold.c" -o "$d/net_hold.o"
    "${cc[@]}" -c "$root/sdk/libnet/src/resolver.c" -o "$d/resolver.o"
    "${cc[@]}" -DPS3DK_PROF_PAL_LV2 -I"$root/sdk/libps3dkprof/include" -I"$root/sdk/libps3dkprof/src/core" \
        -c "$root/sdk/libps3dkprof/src/pal/pal_lv2.c" -o "$d/pal_lv2.o"
    bad=$("$tool-nm" -A -u "$d/net_hold.o" "$d/resolver.o" "$d/pal_lv2.o" | grep -E ' \.?_?pthread_' | head -3 | sed 's/.*\///' | tr '\n' ' ' || true)
    used=$("$tool-nm" -u "$d/net_hold.o" "$d/resolver.o" "$d/pal_lv2.o" | grep -c '__ps3_pthread_' || true)
    if [[ -z $bad && $used -ge 10 ]]; then ok=0; else ok=1; fi; row "$abi: libnet and the profiler use the reserved names only" $ok "$bad, $used reserved"

    "${cc[@]}" -fno-builtin -c "$work/own.c" -o "$d/own.o"
    "${cc[@]}" -c "$work/hold.c" -o "$d/hold.o"
    if "$tool-gcc" $flag "$d/own.o" "$d/hold.o" "$d/pthread.o" "$d/pthread_sched.o" -o "$d/own.elf" 2> "$d/err"; then
        # The program's lock is its own code, the reserved one is librt's, at another place.
        "$tool-nm" "$d/own.elf" > "$d/linked"
        own=$(awk '$3 == ".pthread_mutex_lock" || $3 == "pthread_mutex_lock" { print $1; exit }' "$d/linked")
        lib=$(awk '$3 == ".__ps3_pthread_mutex_lock" || $3 == "__ps3_pthread_mutex_lock" { print $1; exit }' "$d/linked")
        if [[ -n $own && -n $lib && $own != "$lib" ]]; then ok=0; else ok=1; fi; row "$abi: a program keeps its own pthread functions" $ok "$own $lib"
    else
        row "$abi: a program keeps its own pthread functions" 1 "$(head -c 300 "$d/err")"
    fi
done
((fail == 0)) || { echo "librt-pthread-names-test: FAIL"; exit 1; }
echo "librt-pthread-names-test: PASS"
