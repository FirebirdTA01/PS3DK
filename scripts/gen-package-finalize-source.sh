#!/usr/bin/env bash
# gen-package-finalize-source.sh <package_finalize.c> <output.c>
#
# Emits a build-tree copy of PSL1GHT's geohot package_finalize.c that refuses a
# missing, empty, short or unreadable file with one message and exit 1, and
# leaves the file's bytes untouched.  Upstream (tools/geohot/package_finalize.c)
# calls fopen without checking it and reads the PKG header (dataOffset, dataSize,
# the fields at 0x60 and 0x70) without checking the file length, so it segfaults
# on a missing file and reads out of bounds on a short one.
#
# The vendored source is never modified.  Each edit is anchored on a unique line
# of upstream; if upstream changes any anchor the generator fails loudly rather
# than emit a wrong copy.  The validation itself lives in
# scripts/ps3dk-host-input-check.h (one place, audited), included by the copy.
#
# Used by scripts/build-psl1ght.sh, build-psl1ght-host-tools-linux.sh and
# build-host-tools-windows.sh, so all three compile this same corrected copy.
set -euo pipefail
die() { printf "[gen-package-finalize-src] ERROR: %s\n" "$*" >&2; exit 1; }
[[ $# -eq 2 ]] || die "usage: gen-package-finalize-source.sh <package_finalize.c> <output.c>"
src="$1"
dst="$2"
[[ -f "$src" ]] || die "package_finalize.c not found: $src"
mkdir -p "$(dirname "$dst")"

# Work on an LF copy: a CRLF checkout would defeat the line anchors below.
lf="$dst.lf"
tr -d '\r' < "$src" > "$lf"
trap 'rm -f "$lf"' EXIT
src_name="$src"
src="$lf"

# Anchor 1: the include block.  Add the shared check header after the last
# upstream #include so the helpers are visible before main().
n_inc=$(grep -c '^#include <openssl/aes.h>$' "$src" || true)
[[ "$n_inc" -eq 1 ]] || die "expected one '#include <openssl/aes.h>' in $src_name, found $n_inc"
awk '
  /^#include <openssl\/aes.h>$/ {
    print
    print ""
    print "#include \"ps3dk-host-input-check.h\"  /* PS3DK: input checks */"
    next
  }
  { print }
' "$src" > "$dst"

# Anchor 2: the unchecked read in main().  Upstream reads the file with
# fopen/fseek/ftell/malloc/fread and never checks any of it.  Replace that block
# with the checked reader.  We anchor on the exact upstream lines.
n_fopen=$(grep -c '^  FILE \*f=fopen(argv\[1\], "rb");$' "$src" || true)
[[ "$n_fopen" -eq 1 ]] || die "expected one fopen(argv[1]) line in $src_name, found $n_fopen"

# Replace the five-line unchecked read (fopen..fclose) with the checked one.
# The block is:
#   FILE *f=fopen(argv[1], "rb");
#   fseek(f, 0, SEEK_END);
#   int nlen = ftell(f);
#   fseek(f, 0, SEEK_SET);
#   data = (u8*)malloc(nlen);
#   fread(data, 1, nlen, f);
#   fclose(f);
python3 - "$dst" <<'PYEOF'
import sys, re
path = sys.argv[1]
s = open(path, 'r', encoding='utf-8').read()
old = '''  FILE *f=fopen(argv[1], "rb");
  fseek(f, 0, SEEK_END);
  int nlen = ftell(f);
  fseek(f, 0, SEEK_SET);
  data = (u8*)malloc(nlen);
  fread(data, 1, nlen, f);
  fclose(f);
'''
new = '''  /* PS3DK: read and check the file before any header field is used. */
  int64_t nlen64 = ps3dk_read_file(argv[1], &data);
  int nlen = (int)nlen64;
  if (nlen < 0x80) ps3dk_refuse(argv[1], "file is shorter than its PKG header (0x80 bytes)");
  {
    uint32_t magic = ((uint32_t)data[0]<<24)|((uint32_t)data[1]<<16)|((uint32_t)data[2]<<8)|data[3];
    if (magic != 0x7F504B47u) ps3dk_refuse(argv[1], "not a PKG file (bad magic)");
  }
'''
if old not in s:
    sys.stderr.write("[gen-package-finalize-src] ERROR: the unchecked read block did not match; upstream package_finalize.c changed\n")
    sys.exit(1)
s = s.replace(old, new, 1)
open(path, 'w', encoding='utf-8').write(s)
PYEOF

# Anchor 3: dataOffset / dataSize are read as u64 then assigned to int.  Check
# them against the file length before the decrypt loops run.  Anchor on the two
# get_u64 lines that pull them out of the header.
n_off=$(grep -c 'int data_offset = get_u64(&(header->dataOffset));' "$src" || true)
[[ "$n_off" -eq 1 ]] || die "expected one data_offset line in $src_name, found $n_off"
n_size=$(grep -c 'int data_size = get_u64(&(header->dataSize));' "$src" || true)
[[ "$n_size" -eq 1 ]] || die "expected one data_size line in $src_name, found $n_size"

python3 - "$dst" <<'PYEOF'
import sys
path = sys.argv[1]
s = open(path, 'r', encoding='utf-8').read()
old = '''  int data_offset = get_u64(&(header->dataOffset));
  int data_size = get_u64(&(header->dataSize));
'''
new = '''  int data_offset = get_u64(&(header->dataOffset));
  int data_size = get_u64(&(header->dataSize));
  /* PS3DK: the offsets and sizes must lie inside the file, and at least 0x60
   * bytes must follow the data: the tool clears 0x60 bytes behind the data
   * (memset(&data[data_offset+data_size], 0, 0x60)).  Computed in 64 bits and
   * compared by subtraction so a huge or negative value cannot wrap. */
  {
    uint64_t off = get_u64(&(header->dataOffset));
    uint64_t sz  = get_u64(&(header->dataSize));
    uint64_t len = (uint64_t)nlen;
    if (off > len || sz > len - off || (len - off) - sz < 0x60)
      ps3dk_refuse(argv[1], "PKG dataOffset + dataSize + 0x60 trailer lies behind the end of the file");
  }
'''
if old not in s:
    sys.stderr.write("[gen-package-finalize-src] ERROR: the data_offset/data_size block did not match; upstream changed\n")
    sys.exit(1)
s = s.replace(old, new, 1)
open(path, 'w', encoding='utf-8').write(s)
PYEOF

# Anchor 4: the write-back fopen is unchecked: a file that may be read but not
# written crashes at fwrite.  Refuse with one message, exit 1, file unchanged.
# The write-back opens argv[1] again after the checks, so the refusal happens
# before anything is written.
n_wb=$(grep -c 'FILE \*g = fopen(argv\[1\], "wb");' "$src" || true)
[[ "$n_wb" -eq 1 ]] || die "expected one write-back fopen line in $src_name, found $n_wb"
python3 - "$dst" <<'PYEOF'
import sys
path = sys.argv[1]
s = open(path, 'r', encoding='utf-8').read()
old = '''  FILE *g = fopen(argv[1], "wb");
'''
new = '''  FILE *g = fopen(argv[1], "wb");
  if (!g) { ps3dk_refuse(argv[1], "cannot open for writing"); }
'''
if old not in s:
    sys.stderr.write("[gen-package-finalize-src] ERROR: the write-back fopen did not match; upstream changed\n")
    sys.exit(1)
s = s.replace(old, new, 1)
open(path, 'w', encoding='utf-8').write(s)
PYEOF

# Verify the edits landed.
n_chk=$(grep -c 'ps3dk_read_file(argv\[1\]' "$dst" || true)
[[ "$n_chk" -eq 1 ]] || die "the checked read did not land in $dst"
n_magic=$(grep -c 'not a PKG file' "$dst" || true)
[[ "$n_magic" -eq 1 ]] || die "the magic check did not land in $dst"
n_rng=$(grep -c 'dataOffset + dataSize + 0x60 trailer' "$dst" || true)
[[ "$n_rng" -eq 1 ]] || die "the range check did not land in $dst"
n_wb_chk=$(grep -c 'cannot open for writing' "$dst" || true)
[[ "$n_wb_chk" -eq 1 ]] || die "the write-back check did not land in $dst"
