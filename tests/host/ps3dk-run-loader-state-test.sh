#!/usr/bin/env bash
# The loader's pairing key is never readable by others, and a failed import is reported and leaves the old key.
# Builds tests/host/ps3dk-run-loader-state-test.c, then changes state.c in ways that the test must notice.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
name=ps3dk-run-loader-state-test
CC="${CC:-cc}"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$work/include/sys"
echo 'int sys_get_random_number(void *p, unsigned long n);' > "$work/include/sys/random_number.h"
run() { # <name> <sed edit of state.c>
    local d="$work/$1"
    mkdir -p "$d/tests/host" "$d/tools/ps3dk-run/loader" "$d/run"
    cp "$root/tests/host/$name.c" "$d/tests/host/"
    cp -r "$root/tools/ps3dk-run/common" "$d/tools/ps3dk-run/"
    cp -r "$root/tools/ps3dk-run/loader/source" "$d/tools/ps3dk-run/loader/"
    local s="$d/tools/ps3dk-run/loader/source/state.c"
    [ -z "$2" ] || { sed -i "$2" "$s"; cmp -s "$s" "$root/tools/ps3dk-run/loader/source/state.c" && { echo "$name: FAIL $1 changed nothing"; return 2; }; }
    "$CC" -std=gnu11 -D_GNU_SOURCE -g -Wall -Wextra -Wno-unused -fsanitize=address,undefined -I"$work/include" \
        "$d/tests/host/$name.c" "$d/tools/ps3dk-run/common/prn_sha256.c" -o "$d/test" || return 2
    (cd "$d/run" && ../test)
}
run good '' || { echo "$name: FAIL"; exit 1; }
status=0
control() {
    run "$1" "$2" > "$work/$1.log" 2>&1; local rc=$?
    if [ $rc -eq 1 ] && grep -q '^FAIL' "$work/$1.log"; then echo "$name: ok control $1"
    else echo "$name: FAIL control $1 (exit $rc)"; tail -3 "$work/$1.log"; status=1; fi
}
control mode 's/O_EXCL, 0600)/O_EXCL, 0666)/'
control leftover 's/^    unlink(PRN_KEY_FILE ".new");$//; s/ | O_EXCL//; s/ok = chmod([^)]*) == 0 \&\& /ok = /'
control late 's/ok = chmod([^)]*) == 0 \&\& write(fd, key, 32) == 32;/ok = write(fd, key, 32) == 32 \&\& chmod(PRN_KEY_FILE ".new", 0600) == 0;/'
control close 's/if (close(fd) != 0) ok = 0;/close(fd);/'
control cleanup 's/if (!ok) unlink(PRN_KEY_FILE ".new");//'
control rollback 's/if (recover_key() == 0) loader_status/loader_status/'
control only-copy 's/if (had) unlink(PRN_KEY_FILE ".old");  .*/unlink(PRN_KEY_FILE ".old");/; s/if (recover_key() != 0) {.*//'
control at-start 's/^    recover_key();$//'
control at-import 's/if (recover_key() != 0) {.*//'
control copy 's/^    if (had) unlink(PRN_KEY_FILE ".old");$//'
control revoke 's/^    unlink(PRN_KEY_FILE ".old");$//'
control short 's/write(fd, key, 32) == 32/write(fd, key, 32) > 0/'
control folder 's/if (chmod(PRN_STATE_DIR, 0711) != 0)/if (0)/'
control closed 's/^        return;  .*keep the folder closed.*$//'
[ $status -eq 0 ] && echo "$name: PASS"
exit $status
