#!/usr/bin/env bash
# Pointer elements keep their width across ILP32 and LP64 (see
# struct-pointer-chain-parity-test.py): self-test first, then every SDK header.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
python3 "$root/tests/sdk/struct-pointer-chain-parity-test.py" --selftest "$@"
exec python3 "$root/tests/sdk/struct-pointer-chain-parity-test.py" "$@"
