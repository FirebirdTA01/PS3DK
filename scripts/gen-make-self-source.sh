#!/usr/bin/env bash
# gen-make-self-source.sh <make_self.c> <output.c>
#
# Emits a build-tree copy of PSL1GHT's geohot make_self.c whose certified-file header
# data length (the u64 at +0x18) is the size of the data the file actually
# stores after the header: file size minus header length.
#
# Upstream sets it to the input ELF's size.  The segments are stored
# deflated, so the header then claims more data than the file holds.  A
# loader that sanity-checks the header against the file refuses such a file
# before loading it: PS3HEN's VSH plugin loader returns EINVAL when the file
# is shorter than header length + data length, so every real-signed .sprx
# from make_sprx was refused as a VSH plugin while it loaded fine in a game
# process.  Firmware-signed files and scetool's writer both carry the stored
# size.
#
# make_self, make_self_npdrm and make_sprx are one program, so every build of
# them compiles this output (make_sprx through gen-make-sprx-source.sh).  The
# vendored source is never modified; both anchors are asserted so this fails
# loudly if upstream changes either line.
set -euo pipefail
die() { printf "[gen-make-self-src] ERROR: %s\n" "$*" >&2; exit 1; }
[[ $# -eq 2 ]] || die "usage: gen-make-self-source.sh <make_self.c> <output.c>"
src="$1"
dst="$2"
[[ -f "$src" ]] || die "make_self.c not found: $src"
mkdir -p "$(dirname "$dst")"
# Work on an LF copy: a checkout made with CRLF line endings would defeat the
# line anchors below (the generated file is a build input only, never committed).
lf="$dst.lf"
tr -d '\r' < "$src" > "$lf"
trap 'rm -f "$lf"' EXIT
src_name="$src"
src="$lf"

# The upstream assignment this overrides, and the point where the file is
# complete (running_size is then the file size) and not yet written to memory
# or signed: the override must land before the header is copied and hashed.
n_set=$(grep -c 'set_u64(&output_self_header.s_exsize, input_elf_len);' "$src" || true)
[[ "$n_set" -eq 1 ]] \
    || die "expected exactly one s_exsize = input_elf_len site in $src_name, found $n_set: upstream make_self.c changed; re-verify the data length fix"
n_done=$(grep -c '^  // \*\*\*DONE\*\*\*$' "$src" || true)
[[ "$n_done" -eq 1 ]] \
    || die "expected exactly one '  // ***DONE***' line in $src_name, found $n_done: upstream make_self.c changed; re-verify where the file is complete"
n_write=$(grep -c '^  write_self_file_in_memory();$' "$src" || true)
[[ "$n_write" -eq 1 ]] \
    || die "expected exactly one write_self_file_in_memory() call in $src_name, found $n_write"
done_line=$(grep -n '^  // \*\*\*DONE\*\*\*$' "$src" | cut -d: -f1)
write_line=$(grep -n '^  write_self_file_in_memory();$' "$src" | cut -d: -f1)
[[ "$done_line" -lt "$write_line" ]] \
    || die "'// ***DONE***' (line $done_line) is not before write_self_file_in_memory() (line $write_line)"

fix='  set_u64(\&output_self_header.s_exsize, running_size - get_u64(\&(output_self_header.s_shsize))); /* PS3DK: stored data length, not the input ELF size */'
sed "/^  \/\/ \*\*\*DONE\*\*\*\$/a\\
$fix" "$src" > "$dst"

n_fix=$(grep -c 'PS3DK: stored data length' "$dst" || true)
[[ "$n_fix" -eq 1 ]] || die "data length fix landed $n_fix times in $dst, expected once"

# ---------------------------------------------------------------------------
# PS3DK input checks (t_9ff3a3f6): make_self must refuse a missing, empty,
# short or unreadable input ELF with one message and exit 1, and never read a
# header field as an offset or length that lies outside the file.  Upstream's
# read_elf_file() calls fopen without checking it and malloc/fread without
# checking them, and enumerate_segments() uses e_phoff / e_phnum / p_offset /
# p_filesz as offsets without a bound.  The checks live in
# scripts/ps3dk-host-input-check.h; this generator only injects the include and
# the two call sites, each anchored on a unique upstream line.
# ---------------------------------------------------------------------------

# Include the shared check header.  make_self.c includes its own headers by
# relative path ("include/ps3_common.h"); the check header sits in scripts/ and
# the build scripts add -I scripts, so include it by bare name.
n_aes=$(grep -c '^#include <openssl/aes.h>$' "$dst" || true)
[[ "$n_aes" -eq 1 ]] || die "expected one '#include <openssl/aes.h>' in the generated copy, found $n_aes"
sed -i 's|^#include <openssl/aes.h>$|#include <openssl/aes.h>\n#include "ps3dk-host-input-check.h"  /* PS3DK: input checks */|' "$dst"
n_inc=$(grep -c 'ps3dk-host-input-check.h' "$dst" || true)
[[ "$n_inc" -eq 1 ]] || die "the check-header include did not land in $dst"

# Replace the unchecked read_elf_file() body with the checked reader.  Anchor on
# the exact upstream function so a change upstream fails the build.
python3 - "$dst" <<'PYEOF'
import sys
path = sys.argv[1]
s = open(path, 'r', encoding='utf-8').read()
old = '''void read_elf_file(char* filename) {
  FILE *input_elf_file = fopen(filename, "rb");
  fseek(input_elf_file, 0, SEEK_END);
  input_elf_len = ftell(input_elf_file);
  fseek(input_elf_file, 0, SEEK_SET);
  input_elf_data = (u8*)malloc(input_elf_len);
  fread(input_elf_data, 1, input_elf_len, input_elf_file);
  fclose(input_elf_file);
}
'''
new = '''void read_elf_file(char* filename) {
  /* PS3DK: open, measure, allocate and read with every step checked; a missing,
   * empty, unreadable or short-read file is refused here, before any header
   * field is used. */
  unsigned char *ps3dk_data;
  int64_t ps3dk_len = ps3dk_read_file(filename, &ps3dk_data);
  input_elf_len = (int)ps3dk_len;
  input_elf_data = (u8*)ps3dk_data;
}
'''
if old not in s:
    sys.stderr.write("[gen-make-self-src] ERROR: the read_elf_file() body did not match; upstream make_self.c changed\\n")
    sys.exit(1)
s = s.replace(old, new, 1)
open(path, 'w', encoding='utf-8').write(s)
PYEOF
n_reader=$(grep -c 'ps3dk_read_file(filename' "$dst" || true)
[[ "$n_reader" -eq 1 ]] || die "the checked reader did not land in $dst"

# After the ELF header pointer is set, bound-check it against the file length.
n_hdr=$(grep -c '^  input_elf_header = (Elf64_Ehdr\*)input_elf_data;$' "$dst" || true)
[[ "$n_hdr" -eq 1 ]] || die "expected one input_elf_header assignment in the generated copy, found $n_hdr"
sed -i 's|^  input_elf_header = (Elf64_Ehdr\*)input_elf_data;$|  input_elf_header = (Elf64_Ehdr*)input_elf_data;\n  ps3dk_check_elf(input_elf_data, (int64_t)input_elf_len, argv[1]); /* PS3DK: bound-check the ELF headers */|' "$dst"
n_chk=$(grep -c 'ps3dk_check_elf(input_elf_data' "$dst" || true)
[[ "$n_chk" -eq 1 ]] || die "the ELF check did not land in $dst"
