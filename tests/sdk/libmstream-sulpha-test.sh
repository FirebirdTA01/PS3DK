#!/usr/bin/env bash
# The Sulpha calls of libmstream: build ms_sulpha_api.c with the host compiler, run
# tests/sdk/libmstream-sulpha-host.c, then run controls that each break one rule
# and must make the test fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
src="$root/sdk/libmstream/ms_sulpha_api.c"
cc="${CC:-cc}"
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "libmstream-sulpha: FAIL: $*"; status=1; }
command -v "$cc" > /dev/null 2>&1 || { echo "libmstream-sulpha: FAIL: no host C compiler ($cc)"; exit 1; }

build() { # <ms_sulpha_api.c> <output>
    "$cc" -std=c11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Werror -I"$root/sdk/libmstream" -I"$root/tests/sdk/libmstream-host-include" \
        -idirafter "$root/sdk/include" "$1" "$root/sdk/libmstream/ms_lock.c" "$root/tests/sdk/libmstream-sulpha-host.c" -o "$2"
}

build "$src" "$work/host" || { echo "libmstream-sulpha: FAIL: build"; exit 1; }
timeout 60 "$work/host" || fail "host test"

controls=(
    's/memorySize < MIN_MEMORY ||/0 ||/'
    's/(uint64_t)namedObjects \* sizeof(name_slot) + MAX_SHAPES + 16 > (uint64_t)memorySize/0/'
    's/|| namedObjects < 0) return/) return/'
    's/+ 15) \& ~(uintptr_t)15/+ 31) \& ~(uintptr_t)15/'
    's/\tnames = 0;\n//;s/\tname_count = 0;\n//'
    's/names\[i\].type == type \&\& //'
    's/names\[i\].used == 1 \&\& /names[i].used \&\& /'
    's/if (id >= 0) names\[id\].used = 2;//'
    's/\tnames\[ID\].used = 0;/\t(void)ID;/'
    's/ID >= name_count/ID > name_count/'
    's/\tshapes\[id\] = 0;//'
    's/config->compressBusToADPCM = 1;//'
    's/#define MAX_SHAPES 1024/#define MAX_SHAPES 1023/'
    's/#define MAX_SHAPES 1024/#define MAX_SHAPES 1025/'
    's/i < MAX_SHAPES; i++/i < MAX_SHAPES - 1; i++/'
    's/\tMS_LOCKED();\n\tif (!Name) return/\tif (!Name) return/'
    's/return fail(CELL_MS_ERROR_RESOURCEUNAVAIL);\n}\n\nint cellMSSulphaFileDisconnect/return 0;\n}\n\nint cellMSSulphaFileDisconnect/'
)
n=0
for expr in "${controls[@]}"; do
    n=$((n + 1))
    sed -z "$expr" "$src" > "$work/c$n.c"
    cmp -s "$src" "$work/c$n.c" && { fail "control $n does not change the source: $expr"; continue; }
    build "$work/c$n.c" "$work/c$n" > "$work/c$n.log" 2>&1 || { fail "control $n does not build"; tail -3 "$work/c$n.log"; continue; }
    timeout 20 "$work/c$n" > "$work/c$n.run" 2>&1
    rc=$?
    if [ $rc -eq 0 ]; then fail "control $n was not caught: $expr"
    elif [ $rc -eq 124 ]; then fail "control $n only timed out: $expr"
    else echo "libmstream-sulpha: ok control $n caught (exit $rc, $(grep -c '^FAIL' "$work/c$n.run") failing checks)"; fi
done
[ $status -eq 0 ] && echo "libmstream-sulpha: PASS ($n controls)" || echo "libmstream-sulpha: FAIL"
exit $status
