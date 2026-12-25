#!/usr/bin/env bash
# Build and run the prn_net bounded-socket host test.
# Uses only cc(1), -lpthread.  New files only; prn_net.c/h, prn_hmac.c/h,
# prn_sha256.c/h are not modified.
set -euo pipefail

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
BIN="$TMP/prn-io-test.bin"

CC="${CC:-cc}"
if ! command -v "$CC" >/dev/null 2>&1; then
    if [ -x /tmp/gcclink/gcc ]; then CC=/tmp/gcclink/gcc; else
        echo "no C compiler in PATH (tried: $CC)" >&2
        exit 2
    fi
fi

"$CC" -O2 -Wall -Wextra \
      -I tests/host/prn-io-shim \
      -I tools/ps3dk-run/common \
      -include tests/host/prn-io-shim/lv2net.h \
      tests/host/prn-io-test.c \
      tools/ps3dk-run/common/prn_net.c \
      tools/ps3dk-run/common/prn_hmac.c \
      tools/ps3dk-run/common/prn_sha256.c \
      -o "$BIN" \
      -lpthread

[ -x "$BIN" ] || { echo "binary was not built" >&2; exit 3; }

"$BIN"