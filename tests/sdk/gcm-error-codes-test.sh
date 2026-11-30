#!/usr/bin/env bash
# gcm-error-codes-test.sh — the libgcm error codes in <cell/gcm.h> carry the
# platform numbering (0x802100ff, 0x80210001..0x80210005), checked at compile
# time with the host C compiler.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/codes.c" <<'C'
#include <stdint.h>
#include <ppu-types.h>
#include <cell/gcm.h>
#define CHECK(name, value) _Static_assert((uint32_t)(name) == (uint32_t)(value), #name " has the wrong value")
CHECK(CELL_GCM_ERROR_FAILURE,           0x802100ffu);
CHECK(CELL_GCM_ERROR_NO_IO_PAGE_TABLE,  0x80210001u);
CHECK(CELL_GCM_ERROR_INVALID_ENUM,      0x80210002u);
CHECK(CELL_GCM_ERROR_INVALID_VALUE,     0x80210003u);
CHECK(CELL_GCM_ERROR_INVALID_ALIGNMENT, 0x80210004u);
CHECK(CELL_GCM_ERROR_ADDRESS_OVERWRAP,  0x80210005u);
int main(void) { return 0; }
C
inc=(-DATTRIBUTE_PRXPTR= -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
"$CC" -std=c11 -Wall -Wextra -Werror "${inc[@]}" -c "$work/codes.c" -o "$work/c.o"
echo "gcm-error-codes: ok   C11"
echo "gcm-error-codes-test: PASS"
