#!/usr/bin/env bash
# Build and run the host test of the loader hook's /app_home wrappers.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
# The shim keeps the names of CellFsStat's times apart from the host's st_mtime macros.
sed 's/sb->st_mtime = sb->st_atime = sb->st_ctime/sb->st_mtime_ = sb->st_atime_ = sb->st_ctime_/' \
    "$root/tools/ps3dk-run/hook/ps3dk_run_appfs.c" |
    sed 's|"\.\./common/|"|' > "$TMP/ps3dk_run_appfs.c"
# Once with the address and undefined-behaviour checks, once with the thread check.
for san in address,undefined thread; do
    "$CC" -std=gnu11 -O1 -g -Wall -Wextra -Werror "-fsanitize=$san" -D_GNU_SOURCE \
          -I "$TMP" -I "$root/tests/host/ps3dk-run-appfs-shim" -I "$root/tools/ps3dk-run/common" \
          -include reent.h "$root/tests/host/ps3dk-run-appfs-test.c" -o "$TMP/test" -lpthread
    rc=0; "$TMP/test" > "$TMP/log" || rc=$?
    echo "== $san"; cat "$TMP/log"
    [[ $(grep -cE '^(ok  |FAIL) ' "$TMP/log") -eq 75 ]] || { echo "expected 75 checks" >&2; exit 1; }
    [[ $rc -eq 0 ]] || exit "$rc"
done
