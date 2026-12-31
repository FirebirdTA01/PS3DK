#!/usr/bin/env bash
# tools-refuse-bad-input-test.sh — the PSL1GHT-derived host tools refuse a bad
# input with one message and exit 1, and leave no output file behind.
#
# The tools under test (package_finalize, make_self_npdrm, fself, sprxlinker)
# all read a file the caller points them at.  Upstream package_finalize,
# make_self and fself open that file without checking the result and read header
# fields (offsets, sizes, the ELF program/section tables) without checking they
# lie inside the file, so a missing file segfaults, and an empty, 10-byte or
# truncated file either segfaults or, worse, writes an output file and exits 0
# (fself fabricated a 1792-byte output for a 10-byte input).  Our corrected
# copies (scripts/gen-package-finalize-source.sh, gen-fself-source.sh,
# gen-make-self-source.sh, scripts/ps3dk-host-input-check.h) refuse the file
# first; our sprx-linker refuses a non-ELF before libelf sees it.
#
# This test builds each tool twice from the same PSL1GHT source:
#   old  — the unmodified upstream source (the control; shows the defect)
#   new  — the generated corrected copy (the fix)
# and checks the refusal cases, the good path, a mutation run that takes each
# check out once, and an address-sanitizer build of the check.
#
# Dependency discovery: the compiler's default search path first, then the
# directories named by CPPFLAGS/LDFLAGS in the environment.  Missing development
# files are a FAIL with exit 1, not a SKIP: in CI a skip would look green.
#
# usage: tools-refuse-bad-input-test.sh [--psl1ght-src DIR] [--keep]
set -u

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
scripts="$repo_root/scripts"

psl1ght_src=""
keep=0
while [ $# -gt 0 ]; do
    case "$1" in
        --psl1ght-src) psl1ght_src="$2"; shift 2 ;;
        --keep) keep=1; shift ;;
        *) echo "usage: $0 [--psl1ght-src DIR] [--keep]" >&2; exit 2 ;;
    esac
done

cc="${CC:-cc}"
fails=0
pass() { printf 'PASS %s\n' "$*"; }
fail() { printf 'FAIL %s\n' "$*"; fails=$((fails+1)); }

# --- locate the PSL1GHT source -------------------------------------------------
if [ -z "$psl1ght_src" ]; then
    pin="$(sed -n 's/^PSL1GHT_COMMIT="\([0-9a-f]*\)".*/\1/p' "$scripts/bootstrap.sh")"
    [ ${#pin} -eq 40 ] || { echo "FAIL: could not read PSL1GHT_COMMIT from bootstrap.sh" >&2; exit 1; }
    tmp="$(mktemp -d)"
    git -C "$tmp" init -q
    git -C "$tmp" remote add origin https://github.com/ps3dev/PSL1GHT.git
    git -C "$tmp" fetch -q --depth 1 origin "$pin" || { echo "FAIL: fetch PSL1GHT $pin" >&2; exit 1; }
    git -C "$tmp" checkout -q FETCH_HEAD
    psl1ght_src="$tmp/tools"
    trap 'rm -rf "$tmp"' EXIT
fi
geohot="$psl1ght_src/geohot"
fself_src="$psl1ght_src/fself"
[ -f "$geohot/make_self.c" ] && [ -f "$geohot/package_finalize.c" ] \
    || { echo "FAIL: PSL1GHT geohot source missing under $psl1ght_src" >&2; exit 1; }
[ -d "$fself_src/source" ] || { echo "FAIL: PSL1GHT fself source missing" >&2; exit 1; }

# --- build dependencies ------------------------------------------------------------
# The geohot tools need gmp, OpenSSL libcrypto and zlib, and sprx-linker needs
# libelf.  Discovery: the compiler's default search path first; then any
# directory named by -I in CPPFLAGS and -L in LDFLAGS from the environment.
# Missing development files are a FAIL with exit 1 — in CI a skip would look
# green.
have_header() { # $1=header; uses the default search path plus CPPFLAGS -I dirs
    local flags="" d
    for d in ${CPPFLAGS:-}; do
        case "$d" in -I*) flags="$flags $d";; esac
    done
    # shellcheck disable=SC2086
    echo "#include <$1>" | $cc -E -x c - $flags > /dev/null 2>&1
}
have_lib() { # $1=libname; uses the default search path plus LDFLAGS -L dirs
    local flags="" d
    for d in ${LDFLAGS:-}; do
        case "$d" in -L*) flags="$flags $d";; esac
    done
    # Link a trivial main against the lib: a missing lib fails the link, a found
    # one links (the program itself is not run).
    local probe; probe="$(mktemp)"
    printf 'int main(void){return 0;}\n' > "$probe"
    # shellcheck disable=SC2086
    $cc -o "$probe.bin" -x c "$probe" $flags -l"$1" > /dev/null 2>&1
    local rc=$?
    rm -f "$probe" "$probe.bin"
    return $rc
}
dep_includes=""
dep_libdirs=""
dep_missing=""
for h in gmp.h openssl/sha.h zlib.h; do
    if have_header "$h"; then continue; fi
    dep_missing="$dep_missing $h"
done
for l in gmp crypto z elf; do
    if have_lib "$l"; then continue; fi
    case " $dep_missing " in *" lib$l "*) ;; *) dep_missing="$dep_missing lib$l" ;; esac
done
if [ -n "$dep_missing" ]; then
    printf 'FAIL: missing development files:%s (set CPPFLAGS/LDFLAGS or install them)\n' "$dep_missing" >&2
    exit 1
fi
incflags="${CPPFLAGS:-}"
libflags="${LDFLAGS:-}"

work="$(mktemp -d)"
[ "$keep" -eq 1 ] || trap 'rm -rf "$work"' EXIT

# Compile a tool from a source file (plus extra sources) into $work/bin/<name>.
# $1=name $2=defines(space-separated, may be empty) $3..=sources
build_tool() {
    local name="$1"; shift
    local defs="$1"; shift
    local out="$work/bin/$name"
    local flags="-O2 -w"
    local d
    for d in $defs; do flags="$flags -D$d"; done
    # -I for the geohot/fself include dirs, the scripts dir (the check header),
    # and any -I dirs named by CPPFLAGS in the environment.
    flags="$flags -I$geohot -I$fself_src/include -I$scripts $incflags"
    # shellcheck disable=SC2086
    $cc $flags "$@" -lgmp -lcrypto -lz $libflags -o "$out" 2>"$work/build-$name.log" \
        || { echo "FAIL build $name:"; cat "$work/build-$name.log"; exit 1; }
}

mkdir -p "$work/bin" "$work/inputs"

# --- the bad inputs + a good input ------------------------------------------------
inp="$work/inputs"
: > "$inp/empty.bin"                                  # 0 bytes
head -c 10 /dev/urandom > "$inp/ten.bin" 2>/dev/null || printf '0123456789' > "$inp/ten.bin"
printf 'a%.0s' $(seq 256) > "$inp/unreadable.bin"
chmod 000 "$inp/unreadable.bin"
missing="$inp/does_not_exist_$$"

python3 - "$inp" <<'PYEOF'
import struct, sys, os
inp = sys.argv[1]
def elf64be(payload, e_shnum=0, e_shoff=0, e_shentsize=64, e_phentsize=56,
             e_phnum=1, e_phoff=64, e_ident_class=2, seg_type=1,
             seg_offset=None, seg_filesz=None):
    ehsize = 64
    off = ehsize + e_phnum * e_phentsize if e_phnum else ehsize
    if seg_offset is None: seg_offset = off
    if seg_filesz is None: seg_filesz = len(payload)
    ident = b'\x7fELF' + bytes([e_ident_class, 2, 1, 0x66]) + bytes(8)  # 64-bit, big-endian, LV2
    eh = ident + struct.pack('>HHIQQQIHHHHHH', 2, 21, 1, 0x10200,
                             e_phoff, e_shoff, 0, ehsize, e_phentsize,
                             e_phnum, e_shentsize, e_shnum, 0)
    ph = b''
    if e_phnum:
        ph = struct.pack('>IIQQQQQQ', seg_type, 5, seg_offset,
                         0x10000 + seg_offset, 0x10000 + seg_offset,
                         seg_filesz, seg_filesz, 0x10000)
    return eh + ph + payload
open(os.path.join(inp, 'good.elf'), 'wb').write(elf64be(bytes(range(256)) * 64))
# A minimal PKG: magic 0x7F504B47, dataOffset/dataSize inside the file.
data_offset = 0x80; data_size = 0x100
nlen = data_offset + data_size + 0x60 + 0x20
hdr = bytearray(nlen)
struct.pack_into('>I', hdr, 0, 0x7F504B47)
struct.pack_into('>Q', hdr, 0x20, data_offset)
struct.pack_into('>Q', hdr, 0x28, data_size)
for i in range(data_offset, data_offset + data_size): hdr[i] = (i * 7) & 0xff
open(os.path.join(inp, 'good.pkg'), 'wb').write(bytes(hdr))

# A file whose own header claims more than the file holds.
good_elf = open(os.path.join(inp, 'good.elf'), 'rb').read()
good_pkg = open(os.path.join(inp, 'good.pkg'), 'rb').read()
# Cut off in the header: the ELF's program header table (e_phoff=64, one entry
# of 56 bytes, ends at 120) is cut to 100 bytes; the PKG's dataOffset (0x80) is
# cut to 0x40 bytes.
open(os.path.join(inp, 'cut.elf'), 'wb').write(good_elf[:100])
open(os.path.join(inp, 'cut.pkg'), 'wb').write(good_pkg[:0x40])
# An offset + size that lies behind the end of the file.
behind = bytearray(good_pkg)
struct.pack_into('>Q', behind, 0x20, 0x1000)
struct.pack_into('>Q', behind, 0x28, 0x1000)
open(os.path.join(inp, 'behind.pkg'), 'wb').write(bytes(behind))
behind_elf = bytearray(good_elf)
struct.pack_into('>Q', behind_elf, 0x20, 0x10000)   # e_phoff beyond the file
open(os.path.join(inp, 'behind.elf'), 'wb').write(bytes(behind_elf))
# A size field of all FF.
ff = bytearray(good_pkg)
struct.pack_into('>Q', ff, 0x28, 0xFFFFFFFFFFFFFFFF)
open(os.path.join(inp, 'ff.pkg'), 'wb').write(bytes(ff))
# A PKG-shaped file with a bad magic, long enough to pass the length check.
badmagic = bytearray(nlen)
struct.pack_into('>I', badmagic, 0, 0xdeadbeef)
struct.pack_into('>Q', badmagic, 0x20, data_offset)
struct.pack_into('>Q', badmagic, 0x28, data_size)
for i in range(data_offset, data_offset + data_size): badmagic[i] = (i * 7) & 0xff
open(os.path.join(inp, 'badmagic.pkg'), 'wb').write(bytes(badmagic))

# Test A: a good ELF whose section header table (e_shnum=1, e_shentsize=64)
# sits behind the end of the file.
a_elf = elf64be(bytes(range(256)) * 64, e_shnum=1, e_shoff=0x10000)
open(os.path.join(inp, 'a-shboff.elf'), 'wb').write(a_elf)
# Test B: an ELF of exactly 64 bytes with no program and no section entries.
b_elf = elf64be(b'', e_phnum=0, e_shnum=0)
assert len(b_elf) == 64, len(b_elf)
open(os.path.join(inp, 'b-64.elf'), 'wb').write(b_elf)
# Test C: e_phentsize = 0; data[4] = 1 (32-bit class); a segment of type 4
# (PT_NOTE) whose offset + size lies behind the end.
c_ph0 = bytearray(good_elf)
struct.pack_into('>H', c_ph0, 0x36, 0)
open(os.path.join(inp, 'c-phentsize0.elf'), 'wb').write(bytes(c_ph0))
c_32 = bytearray(good_elf)
c_32[4] = 1
open(os.path.join(inp, 'c-class32.elf'), 'wb').write(bytes(c_32))
c_note = elf64be(bytes(range(256)) * 64, seg_type=4, seg_offset=0x10000)
open(os.path.join(inp, 'c-note-behind.elf'), 'wb').write(c_note)
# A first program-header entry whose p_filesz has the top bit set: read as an
# unsigned size it is enormous, read as a signed one it is negative.
c_ffsz = bytearray(good_elf)
struct.pack_into('>Q', c_ffsz, 64 + 0x20, 0xFFFFFFFFFFFFFFFF)
open(os.path.join(inp, 'c-filesz-ff.elf'), 'wb').write(bytes(c_ffsz))
# Test D: a PKG whose dataOffset + dataSize is exactly the file length — no
# 0x60 trailer behind the data.
d_pkg = bytearray(good_pkg)
struct.pack_into('>Q', d_pkg, 0x28, len(good_pkg) - 0x80)
open(os.path.join(inp, 'd-no-trailer.pkg'), 'wb').write(bytes(d_pkg))
# Test E: a good PKG that may be read but not written (mode 0444).
open(os.path.join(inp, 'e-readonly.pkg'), 'wb').write(good_pkg)
os.chmod(os.path.join(inp, 'e-readonly.pkg'), 0o444)

# Mutation-specific files: refused ONLY by the check being mutated.
# mut-phentsize0.elf: e_phentsize = 0, all other fields correct.
mut_phentsize0 = bytearray(good_elf)
struct.pack_into('>H', mut_phentsize0, 0x36, 0)
open(os.path.join(inp, 'mut-phentsize0.elf'), 'wb').write(bytes(mut_phentsize0))
# mut-phentsize55.elf: e_phentsize = 55 (one byte too small), all other fields correct.
mut_phentsize55 = bytearray(good_elf)
struct.pack_into('>H', mut_phentsize55, 0x36, 55)
open(os.path.join(inp, 'mut-phentsize55.elf'), 'wb').write(bytes(mut_phentsize55))
# mut-last-seg-not-ptload.elf: two segments, the second is PT_NOTE (type 4) and
# lies outside the file.  Only the p_filesz check refuses it; the PT_LOAD-only
# mutation (hdr-no-all-seg) would accept it.
def elf64be_two_seg_mixed(payload1, payload2, seg_type2=4):
    ehsize = 64; e_phnum = 2; e_phentsize = 56; e_phoff = ehsize
    off1 = ehsize + e_phnum * e_phentsize; filesz1 = len(payload1)
    off2 = off1 + filesz1; filesz2 = len(payload2)
    ident = b'\x7fELF' + bytes([2, 2, 1, 0x66]) + bytes(8)
    eh = ident + struct.pack('>HHIQQQIHHHHHH', 2, 21, 1, 0x10200,
                             e_phoff, 0, 0, ehsize, e_phentsize,
                             e_phnum, 64, 0, 0)
    ph1 = struct.pack('>IIQQQQQQ', 1, 5, off1, 0x10000 + off1, 0x10000 + off1,
                      filesz1, filesz1, 0x10000)
    ph2 = struct.pack('>IIQQQQQQ', seg_type2, 5, off2, 0x10000 + off2, 0x10000 + off2,
                      filesz2, filesz2, 0x10000)
    return eh + ph1 + ph2 + payload1 + payload2
mut_last_seg = elf64be_two_seg_mixed(bytes(range(256)) * 16, bytes(range(256)) * 16, seg_type2=4)
open(os.path.join(inp, 'mut-last-seg-not-ptload.elf'), 'wb').write(mut_last_seg[:-100])
PYEOF

# --- the four tools, old (control) and new (fix) -------------------------------------
build_tool make_self_npdrm_old NPDRM "$geohot/make_self.c"
"$scripts/gen-make-self-source.sh" "$geohot/make_self.c" "$work/gen-make-self.c"
build_tool make_self_npdrm_new NPDRM "$work/gen-make-self.c"
build_tool fself_old "" "$fself_src/source/main.c" "$fself_src/source/self.c" "$fself_src/source/tools.c" "$fself_src/source/sha1.c"
"$scripts/gen-fself-source.sh" "$fself_src/source/main.c" "$work/gen-fself-main.c"
build_tool fself_new "" "$work/gen-fself-main.c" "$fself_src/source/self.c" "$fself_src/source/tools.c" "$fself_src/source/sha1.c"
build_tool package_finalize_old "" "$geohot/package_finalize.c"
"$scripts/gen-package-finalize-source.sh" "$geohot/package_finalize.c" "$work/gen-package-finalize.c"
build_tool package_finalize_new "" "$work/gen-package-finalize.c"
$cc -O2 -w "$repo_root/tools/sprx-linker/sprx-linker.c" -lelf $libflags -o "$work/bin/sprxlinker_new" 2>"$work/build-sprx.log" \
    || { echo "FAIL build sprxlinker:"; cat "$work/build-sprx.log"; exit 1; }

# --- the bad-input matrix --------------------------------------------------------------
# Each tool is run on each bad input.  We check: exit code exactly 1, exactly one
# line of output (the message), the input bytes unchanged, and no output file left.
check_refuse() {
    local tool="$1" input="$2"
    local out="$work/out.$$"
    rm -f "$out"
    local before=""
    [ -f "$input" ] && before="$(md5sum "$input" 2>/dev/null | cut -d' ' -f1)"
    local stderr_file="$work/err.$$"
    # shellcheck disable=SC2086
    "$work/bin/$tool" "$input" "$out" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >"$work/stdout.$$" 2>"$stderr_file"
    local rc=$?
    local nlines
    nlines=$(cat "$work/stdout.$$" "$stderr_file" 2>/dev/null | grep -c . || true)
    local after=""
    [ -f "$input" ] && after="$(md5sum "$input" 2>/dev/null | cut -d' ' -f1)"
    local label="$tool on $(basename "$input")"
    rm -f "$work/stdout.$$" "$stderr_file"
    if [ "$rc" -ne 1 ]; then
        fail "$label: exit $rc (want 1)"
        return
    fi
    if [ "$nlines" -ne 1 ]; then
        fail "$label: $nlines output lines (want exactly 1)"
        return
    fi
    if [ -f "$input" ] && [ "$before" != "$after" ]; then
        fail "$label: input bytes changed"
        return
    fi
    if [ -f "$out" ]; then
        fail "$label: left an output file behind"
        rm -f "$out"
        return
    fi
    pass "$label: exit 1, one message, input unchanged, no output"
}

# The bad inputs every tool must refuse.  b-64.elf (exactly 64 bytes, no entries)
# is a structurally valid ELF header, so the tools may accept it; it is exercised
# by the sanitizer build only (test B: no read past the end), not by the refusal
# matrix.
bad_inputs=("$missing" "$inp/empty.bin" "$inp/ten.bin" "$inp/unreadable.bin" \
    "$inp/cut.elf" "$inp/behind.elf" "$inp/cut.pkg" "$inp/behind.pkg" "$inp/ff.pkg" "$inp/badmagic.pkg" \
    "$inp/a-shboff.elf" "$inp/c-phentsize0.elf" "$inp/c-class32.elf" "$inp/c-note-behind.elf" \
    "$inp/c-filesz-ff.elf" "$inp/mut-phentsize0.elf" "$inp/mut-phentsize55.elf" "$inp/mut-last-seg-not-ptload.elf" \
    "$inp/d-no-trailer.pkg" "$inp/e-readonly.pkg")

echo "=== bad-input matrix (new/fixed tools) ==="
for tool in package_finalize_new make_self_npdrm_new fself_new sprxlinker_new; do
    for input in "${bad_inputs[@]}"; do
        check_refuse "$tool" "$input"
    done
done

# --- Test F: the control (old) tools on the four first bad inputs ----------------------
# At least one of the four tools must NOT refuse each of the four first bad inputs
# (missing, empty, 10 bytes, unreadable): that is the defect the fix guards.
echo "=== control (old tools) on the four first bad inputs ==="
for input in "$missing" "$inp/empty.bin" "$inp/ten.bin" "$inp/unreadable.bin"; do
    refused_all=1
    for tool in package_finalize_old make_self_npdrm_old fself_old; do
        out="$work/ctl-out.$$"; rm -f "$out"
        "$work/bin/$tool" "$input" "$out" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
        rc=$?
        [ "$rc" -eq 1 ] || refused_all=0
        rm -f "$out"
    done
    if [ "$refused_all" -eq 1 ]; then
        fail "control on $(basename "$input"): every old tool refused it (the defect is not demonstrated)"
    else
        pass "control on $(basename "$input"): at least one old tool does not refuse"
    fi
done

# --- the good path (g): a good input still produces output ------------------------------
echo "=== good path ==="
check_good() {
    local tool="$1" input="$2"
    local out="$work/good-out.$$"
    rm -f "$out"
    # shellcheck disable=SC2086
    "$work/bin/$tool" "$input" "$out" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >"$work/stdout.$$" 2>"$work/stderr.$$"
    local rc=$?
    rm -f "$work/stdout.$$" "$work/stderr.$$"
    if [ "$rc" -ne 0 ] || [ ! -f "$out" ]; then
        fail "$tool on $(basename "$input"): exit $rc, output $([ -f "$out" ] && echo present || echo missing) (want exit 0, output present)"
        rm -f "$out"
        return
    fi
    pass "$tool on $(basename "$input"): exit 0, output produced"
    rm -f "$out"
}
check_good make_self_npdrm_new "$inp/good.elf"
check_good fself_new "$inp/good.elf"

# package_finalize finalises the PKG in place: it rewrites the input file itself
# and ignores any second argument, so there is no separate output file.  The good
# path is "the input file is finalised (its bytes change) and the tool exits 0".
pf_good() {
    local work_pkg="$work/pf-good.$$"
    cp "$inp/good.pkg" "$work_pkg"
    local before; before="$(md5sum "$work_pkg" | cut -d' ' -f1)"
    "$work/bin/package_finalize_new" "$work_pkg" >/dev/null 2>&1
    local rc=$?
    local after; after="$(md5sum "$work_pkg" | cut -d' ' -f1)"
    if [ "$rc" -ne 0 ]; then
        fail "package_finalize good path: exit $rc (want 0)"; rm -f "$work_pkg"; return
    fi
    if [ "$before" = "$after" ]; then
        fail "package_finalize good path: input unchanged (want finalised in place)"; rm -f "$work_pkg"; return
    fi
    pass "package_finalize good path: exit 0, input finalised in place"
    rm -f "$work_pkg"
}
pf_good

# --- the good path is byte-identical to the old tool (where the old tool is deterministic) ---
# fself is deterministic, so whole-file equality is required.  make_self uses GMP
# mpz_urandomb for the signature, so two runs of the SAME tool differ in the
# signature region; and the new tool also writes the certified-file header data
# length the way the data-length fix does, while the unmodified old tool writes
# the input ELF size there.  Both differences are expected, so the make_self
# check names the differing regions and verifies they are only the GMP-signature
# region (non-deterministic between runs of the old tool) and the header
# data-length field.
echo "=== good-path byte comparison ==="
compare_deterministic() {
    local tool_old="$1" tool_new="$2" input="$3" label="$4"
    local o="$work/cmp-old.$$" n="$work/cmp-new.$$"
    rm -f "$o" "$n"
    "$work/bin/$tool_old" "$input" "$o" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
    "$work/bin/$tool_new" "$input" "$n" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
    if [ ! -f "$o" ] || [ ! -f "$n" ]; then
        fail "$label: old or new produced no output"
        rm -f "$o" "$n"; return
    fi
    if cmp -s "$o" "$n"; then
        pass "$label: old and new output byte-identical"
    else
        fail "$label: old and new output differ (not deterministic)"
    fi
    rm -f "$o" "$n"
}
compare_deterministic fself_old fself_new "$inp/good.elf" "fself good path"

# package_finalize: run old and new on identical copies of the good PKG; the
# finalised files must be byte-identical (the finalisation is deterministic).
pf_compare() {
    local a="$work/pf-cmp-old.$$" b="$work/pf-cmp-new.$$"
    cp "$inp/good.pkg" "$a"; cp "$inp/good.pkg" "$b"
    "$work/bin/package_finalize_old" "$a" >/dev/null 2>&1
    "$work/bin/package_finalize_new" "$b" >/dev/null 2>&1
    if [ ! -f "$a" ] || [ ! -f "$b" ]; then
        fail "package_finalize good path: old or new produced no output"; rm -f "$a" "$b"; return
    fi
    if cmp -s "$a" "$b"; then
        pass "package_finalize good path: old and new finalised output byte-identical"
    else
        fail "package_finalize good path: old and new finalised output differ"
    fi
    rm -f "$a" "$b"
}
pf_compare

# make_self: name the differing regions and verify they are only the GMP-signature
# region (non-deterministic between runs of the old tool) and the header
# data-length field (the data-length fix).
make_self_structural() {
    local n="$work/ms-n.$$"
    rm -f "$n" "$work"/ms-o*
    "$work/bin/make_self_npdrm_new" "$inp/good.elf" "$n"  UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
    # Run the old tool several times: the GMP signature is a fixed-position blob
    # whose content is random, so the positions that vary between runs are the blob.
    local i
    for i in 1 2 3 4; do
        "$work/bin/make_self_npdrm_old" "$inp/good.elf" "$work/ms-o$i" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
    done
    if [ ! -f "$n" ] || [ ! -f "$work/ms-o1" ]; then
        fail "make_self good path: old or new produced no output"; rm -f "$n" "$work"/ms-o*; return
    fi
    python3 - "$n" "$work" <<'PYEOF'
import sys, glob, os
n_path=sys.argv[1]; work=sys.argv[2]
n=open(n_path,'rb').read()
olds=[open(p,'rb').read() for p in sorted(glob.glob(os.path.join(work,'ms-o*')))]
def runs(x,y):
    r=[];i=0
    while i<len(x):
        if x[i]!=y[i]:
            j=i
            while j<len(x) and x[j]!=y[j]: j+=1
            r.append((i,j));i=j
        else:i+=1
    return r
# The GMP signature is a fixed-position blob whose content is random.  A byte
# position is part of the blob if it varies between any two old runs.
gmp_positions=set()
for a in range(len(olds)):
    for b in range(a+1,len(olds)):
        for s,e in runs(olds[a],olds[b]):
            gmp_positions.update(range(s,e))
new_diff=runs(olds[0],n)
def all_gmp(s,e):
    return all(p in gmp_positions for p in range(s,e))
structural=[(s,e) for s,e in new_diff if not all_gmp(s,e)]
# The only structural difference is the header data-length field (the data-length
# fix: the unmodified writer stores the input ELF size there, the fixed writer
# the stored data length).  It is a short run in the self header.
ok = len(structural) <= 1 and all(s < 0x40 and (e-s) <= 8 for s,e in structural)
named=[]
if gmp_positions:
    named.append("GMP signature blob [%d,%d)"%(min(gmp_positions),max(gmp_positions)+1))
for s,e in structural: named.append("header data-length field [%d,%d)"%(s,e))
print(("PASS make_self good path: new differs from old only in: "+", ".join(named)) if ok else "FAIL make_self good path: unexpected structural difference(s): "+", ".join("[%d,%d)"%(s,e) for s,e in new_diff))
sys.exit(0 if ok else 1)
PYEOF
    if [ $? -ne 0 ]; then fails=$((fails+1)); fi
    rm -f "$n" "$work"/ms-o*
}
make_self_structural

# --- Test H: a real good file --------------------------------------------------------
# A hello program built by our toolchain would be the real good input.  Without a
# PPU toolchain on this host there is none; say so rather than pretend.
if command -v powerpc64-ps3-elf-gcc > /dev/null 2>&1; then
    echo "H: a PPU toolchain is present; a real hello program can be used as the good input"
    pass "test H: PPU toolchain present (real good file available)"
else
    echo "H: no PPU toolchain on this host; no real hello-program good file available here"
fi

# --- mutation run: take each check out once, a test line must fail -----------------------
echo "=== mutation run ==="
# Each mutation removes one check from the generated copy and rebuilds the tool;
# the bad-input matrix must then FAIL for at least one input.  We run the matrix
# against the mutated tool and require a non-zero fail count.
# A mutated tool may write into its input (package_finalize works in place),
# so every mutated run gets its own copy.
fresh_copy() {
    rm -f "$work/mut-in"
    [ -e "$1" ] && cp -p "$1" "$work/mut-in" 2>/dev/null
    return 0
}
inp_before_md5="$(md5sum "$inp"/* 2>/dev/null | sort)"
mutate_and_check() {
    local name="$1" tool="$2" src="$3"; shift 3
    local mutated="$work/mut-$name.c"
    cp "$src" "$mutated"
    # Apply the mutation (caller-provided sed/python) — here we just remove a check.
    "$@" "$mutated"
    local mout="$work/bin/mut-$name"
    # fself is several source files linked together; the others are unmodified.
    local extra_srcs=""
    [ "$tool" = fself ] && extra_srcs="$fself_src/source/self.c $fself_src/source/tools.c $fself_src/source/sha1.c"
    # shellcheck disable=SC2086
    $cc -O2 -w -I"$geohot" -I"$fself_src/include" -I"$scripts" $incflags -DNPDRM "$mutated" $extra_srcs -lgmp -lcrypto -lz $libflags -o "$mout" 2>/dev/null
    if [ ! -x "$mout" ]; then
        # A mutation that breaks compilation is not a useful mutation: the test
        # must show a check being removed makes a test LINE fail, not the build.
        fail "mutation $name: build failed (mutation did not produce a compilable tool)"
        return
    fi
    local caught=0
    for input in "${bad_inputs[@]}"; do
        fresh_copy "$input"
        local out="$work/mut-out.$$"; rm -f "$out"
        "$mout" "$work/mut-in" "$out" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
        local rc=$?
        [ "$rc" -ne 1 ] && caught=1
        rm -f "$out"
    done
    if [ "$caught" -eq 1 ]; then
        pass "mutation $name: removing a check made a test line fail"
    else
        fail "mutation $name: removing a check did NOT fail any test line"
    fi
}

# Mutation 1: package_finalize — remove the PKG magic check.
mutate_and_check pf-no-magic package_finalize "$work/gen-package-finalize.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("if (magic != 0x7F504B47u) ps3dk_refuse","if (0) ps3dk_refuse");open(p,"w").write(s)'
# Mutation 2: package_finalize — remove the dataOffset/dataSize range check.
mutate_and_check pf-no-range package_finalize "$work/gen-package-finalize.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("if (off > len || sz > len - off || (len - off) - sz < 0x60)","if (0)");open(p,"w").write(s)'
# Mutation 3: make_self — remove the ELF bound-check call.
mutate_and_check ms-no-chk make_self_npdrm "$work/gen-make-self.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("ps3dk_check_elf(input_elf_data, (int64_t)input_elf_len, argv[1]);",";");open(p,"w").write(s)'
# Mutation 4: fself — remove the ELF bound-check call.
mutate_and_check fs-no-chk fself "$work/gen-fself-main.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("ps3dk_check_elf((const unsigned char *)elf_data, (int64_t)elf_len, iofile[0]);",";");open(p,"w").write(s)'
# Mutation 5: package_finalize — remove the write-back fopen check.
mutate_and_check pf-no-wb package_finalize "$work/gen-package-finalize.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("if (!g) { ps3dk_refuse(argv[1], \"cannot open for writing\"); }",";");open(p,"w").write(s)'

# Header mutations: edits 1, 2 and 3 live in scripts/ps3dk-host-input-check.h,
# not in the generated .c, so they are mutated by copying the header, editing the
# copy, and building make_self with the copy first on the include path so it
# shadows the real header.
mutate_header_and_check() {
    local name="$1" tool="$2"; shift 2
    local hdr="$work/mut-hdr-$name.h"
    cp "$scripts/ps3dk-host-input-check.h" "$hdr"
    "$@" "$hdr"
    local hdrdir="$work/mut-hdrdir-$name"
    mkdir -p "$hdrdir"
    cp "$hdr" "$hdrdir/ps3dk-host-input-check.h"
    local mout="$work/bin/mut-$name"
    local extra_srcs=""
    [ "$tool" = fself ] && extra_srcs="$fself_src/source/self.c $fself_src/source/tools.c $fself_src/source/sha1.c"
    local src="$work/gen-make-self.c"
    [ "$tool" = fself ] && src="$work/gen-fself-main.c"
    # The mutated header dir goes FIRST so it shadows scripts/.
    # shellcheck disable=SC2086
    $cc -O2 -w -I"$hdrdir" -I"$geohot" -I"$fself_src/include" -I"$scripts" $incflags -DNPDRM "$src" $extra_srcs -lgmp -lcrypto -lz $libflags -o "$mout" 2>/dev/null
    if [ ! -x "$mout" ]; then
        fail "mutation $name: build failed (mutation did not produce a compilable tool)"
        return
    fi
    local caught=0
    for input in "${bad_inputs[@]}"; do
        fresh_copy "$input"
        local out="$work/mut-out.$$"; rm -f "$out"
        "$mout" "$work/mut-in" "$out" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
        local rc=$?
        [ "$rc" -ne 1 ] && caught=1
        rm -f "$out"
    done
    if [ "$caught" -eq 1 ]; then
        pass "mutation $name: removing a check made a test line fail"
    else
        fail "mutation $name: removing a check did NOT fail any test line"
    fi
}

# Mutation 6 (edit 1): the header — read e_shnum from the wrong offset (0x40
# instead of 0x3C), so the section check never works and a file of exactly 64
# bytes is read past its end.
mutate_header_and_check hdr-shnum-off make_self_npdrm \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("int64_t e_shnum    = PS3DK_U16(data + 0x3C);","int64_t e_shnum    = PS3DK_U16(data + 0x40);");open(p,"w").write(s)'
# Mutation 7 (edit 2): the header — remove the e_phentsize != 56 check.
mutate_header_and_check hdr-no-phentsize make_self_npdrm \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("if (e_phnum > 0 && e_phentsize != 56) {","if (0) {");open(p,"w").write(s)'
# Mutation 8 (edit 3): the header — check only PT_LOAD again (restore the type
# filter), so a non-PT_LOAD segment behind the end is not refused.  The current
# header reads no p_type, so the mutation reads it inline and filters on it.
mutate_header_and_check hdr-no-all-seg make_self_npdrm \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("if (p_filesz != 0 && !ps3dk_has_len(length, p_offset, p_filesz)) {","if (PS3DK_U32(ph + 0x00) == 1 && !ps3dk_has_len(length, p_offset, p_filesz)) {");open(p,"w").write(s)'
# Mutation 9 (edit 6): package_finalize — remove the 0x60 trailer check.
mutate_and_check pf-no-trailer package_finalize "$work/gen-package-finalize.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("|| (len - off) - sz < 0x60","");open(p,"w").write(s)'

# Verify that no input file was modified by any mutated tool.
inp_after_md5="$(md5sum "$inp"/* 2>/dev/null | sort)"
if [ "$inp_before_md5" != "$inp_after_md5" ]; then
    fail "mutation run modified an input file"
    diff <(echo "$inp_before_md5") <(echo "$inp_after_md5") || true
fi

# --- Test B: an address-sanitizer build of the check ----------------------------------
# Build the check once with -fsanitize=address,undefined and run ALL bad inputs
# through it: no sanitizer report may appear.
echo "=== sanitizer build ==="
san_src="$work/san-check.c"
cat > "$san_src" <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps3dk-host-input-check.h"
int main(int argc, char **argv) {
    (void)argc;
    unsigned char *data = NULL;
    int64_t len = ps3dk_read_file(argv[1], &data);
    /* The PKG tools read the header fields directly; exercise the ELF check on
     * every input too, so a bad ELF is refused by the check as well. */
    ps3dk_check_elf(data, len, argv[1]);
    free(data);
    return 0;
}
EOF
san_bin="$work/bin/san-check"
# shellcheck disable=SC2086
$cc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$scripts" -DPS3DK_SANITIZER "$san_src" -o "$san_bin" 2>"$work/build-san.log" \
    || { echo "FAIL build sanitizer check:"; cat "$work/build-san.log"; exit 1; }
san_clean=1
# The sanitizer runs over every bad input plus b-64.elf (test B: an ELF of
# exactly 64 bytes with no entries must not be read past its end).
san_inputs=("${bad_inputs[@]}" "$inp/b-64.elf")
for input in "${san_inputs[@]}"; do
    out="$work/san-out"; rm -f "$out"
    # The sanitizer aborts on a report; the check itself exits 1 on a refusal.
    ASAN_OPTIONS=halt_on_error=1:abort_on_error=0 "$san_bin" "$input" >"$work/san-stdout" 2>"$work/san-stderr"
    rc=$?
    if grep -qE "AddressSanitizer|UndefinedBehaviorSanitizer|runtime error" "$work/san-stderr" 2>/dev/null; then
        fail "sanitizer on $(basename "$input"): $(head -1 "$work/san-stderr")"
        san_clean=0
    fi
    rm -f "$work/san-stdout" "$work/san-stderr"
done
[ "$san_clean" -eq 1 ] && pass "sanitizer: clean on all bad inputs"

echo
if [ "$fails" -eq 0 ]; then
    echo "tools-refuse-bad-input: PASS"
    exit 0
else
    echo "tools-refuse-bad-input: FAIL ($fails)"
    exit 1
fi
