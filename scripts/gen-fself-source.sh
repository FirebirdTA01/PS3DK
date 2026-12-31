#!/usr/bin/env bash
# gen-fself-source.sh <fself-main.c> <output.c>
#
# Emits a build-tree copy of PSL1GHT's fself source/main.c that refuses a
# missing, empty, short or unreadable input with one message and exit 1, and
# leaves no output file behind.  Upstream main.c opens the input with fopen and
# only guards the read with `if(f)`: when the file is missing, f is NULL, the
# block is skipped, and elf_read_elf_header(NULL, ...) is called anyway, so the
# tool segfaults; on an empty or short file it reads a header whose offsets lie
# outside the file and, worse, writes an output file and exits 0.
#
# fself's self.c (self_read_headers) is NOT used by main.c — main.c has its own
# read path — so self.c is left alone (checked with git grep: main.c never calls
# self_read_headers).  The validation lives in scripts/ps3dk-host-input-check.h;
# this generator only injects the include and replaces the read block, each
# anchored on a unique upstream line.  If upstream changes an anchor the
# generator fails loudly rather than emit a wrong copy.
#
# Used by scripts/build-psl1ght.sh, build-psl1ght-host-tools-linux.sh and
# build-host-tools-windows.sh, so all three compile this same corrected copy.
set -euo pipefail
die() { printf "[gen-fself-src] ERROR: %s\n" "$*" >&2; exit 1; }
[[ $# -eq 2 ]] || die "usage: gen-fself-source.sh <fself-main.c> <output.c>"
src="$1"
dst="$2"
[[ -f "$src" ]] || die "fself main.c not found: $src"
mkdir -p "$(dirname "$dst")"

lf="$dst.lf"
tr -d '\r' < "$src" > "$lf"
trap 'rm -f "$lf"' EXIT
src_name="$src"
src="$lf"

# Inject the include after the first #include line.
n_first_inc=$(grep -c '^#include' "$src" || true)
[[ "$n_first_inc" -ge 1 ]] || die "no #include line found in $src_name"
awk '
  !done && /^#include/ { print; print "#include \"ps3dk-host-input-check.h\"  /* PS3DK: input checks */"; done=1; next }
  { print }
' "$src" > "$dst"
n_inc=$(grep -c 'ps3dk-host-input-check.h' "$dst" || true)
[[ "$n_inc" -eq 1 ]] || die "the check-header include did not land in $dst"

# Replace the unchecked read block with the checked reader + ELF bound check.
python3 - "$dst" <<'PYEOF'
import sys
path = sys.argv[1]
s = open(path, 'r', encoding='utf-8').read()
old = '''		f = fopen(iofile[0],"rb");
		if(f) {
			fseek(f,0,SEEK_END);
			elf_len = ftell(f);
			fseek(f,0,SEEK_SET);

			elf_data = malloc(elf_len);
			ret = fread(elf_data,1,elf_len,f);

			fclose(f);

			if(ret!=elf_len) fail("Failed reading ELF");
		}

		elf_read_elf_header(elf_data,&elf_header);
'''
new = '''		/* PS3DK: read and check the input before any header field is used.
		 * Upstream guarded only the read with if(f); a missing file left
		 * elf_data NULL and elf_read_elf_header(NULL, ...) was called anyway. */
		{
			unsigned char *ps3dk_data;
			int64_t ps3dk_len = ps3dk_read_file(iofile[0], &ps3dk_data);
			elf_data = (char *)ps3dk_data;
			elf_len = (int)ps3dk_len;
			ps3dk_check_elf((const unsigned char *)elf_data, (int64_t)elf_len, iofile[0]);
		}

		elf_read_elf_header(elf_data,&elf_header);
'''
if old not in s:
    sys.stderr.write("[gen-fself-src] ERROR: the fself read block did not match; upstream main.c changed\\n")
    sys.exit(1)
s = s.replace(old, new, 1)
open(path, 'w', encoding='utf-8').write(s)
PYEOF
n_reader=$(grep -c 'ps3dk_read_file(iofile\[0\]' "$dst" || true)
[[ "$n_reader" -eq 1 ]] || die "the checked reader did not land in $dst"
n_chk=$(grep -c 'ps3dk_check_elf' "$dst" || true)
[[ "$n_chk" -ge 1 ]] || die "the ELF check did not land in $dst"
