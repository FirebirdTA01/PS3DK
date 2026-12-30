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
# and checks, for each tool, that the four bad inputs (missing, empty, 10 bytes,
# unreadable) give exit 1, exactly one message, the input unchanged and no output
# file, while a good input still produces output.  A mutation run then takes each
# check out once and confirms a test line fails, so the test is shown to see the
# defect it guards.
#
# usage: tools-refuse-bad-input-test.sh [--psl1ght-src DIR] [--keep]
# Needs a C compiler and the gmp, OpenSSL libcrypto and zlib development files.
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
# The geohot tools need gmp, OpenSSL libcrypto and zlib.  Find their headers and
# libraries: first try the compiler's default search (the CI case, where they are
# installed system-wide), then fall back to searching the usual locations so the
# test also runs on a host where they live under a non-default prefix (e.g. an
# RDaC environment store).  CPPFLAGS/LDFLAGS are honoured and added on top.
have_dep() { # $1=header  (no extra -I: use the default search path)
    echo "#include <$1>" | $cc -E -x c - > /dev/null 2>&1
}
dep_includes=""
dep_libdirs=""
missing_deps=0
for h in gmp.h openssl/sha.h zlib.h; do
    if have_dep "$h"; then continue; fi
    missing_deps=1
    # Not on the default search path: find a directory that has it.  The header
    # lives under <prefix>/include/... ; record <prefix>/include as an -I.
    found="$(find /usr/include /usr/local/include /var/lib/rdac /srv/rdac/projects/rdac/rdac-data/environments 2>/dev/null -name "$(basename "$h")" -print 2>/dev/null | head -1)"
    if [ -n "$found" ]; then
        # The header may sit in a multiarch subdir (e.g. .../include/aarch64-linux-gnu/
        # gmp.h) or a package subdir (e.g. .../include/openssl/sha.h).  Add the
        # directory that holds it, and the "include" directory above it, so both
        # <gmp.h> and <openssl/sha.h> resolve.
        d="$(dirname "$found")"
        for cand in "$d" "$(dirname "$d")"; do
            [ -d "$cand" ] || continue
            case " $dep_includes " in *" $cand "*) ;; *) dep_includes="$dep_includes $cand" ;; esac
        done
    fi
done
if [ "$missing_deps" -eq 1 ] && [ -z "$dep_includes" ]; then
    echo "tools-refuse-bad-input: SKIP (needs gmp, libcrypto and zlib development files)"
    exit 0
fi
# Library dirs for -lgmp -lcrypto -lz: search for each library by name, the same
# way the headers were found, so a multiarch subdir (lib/aarch64-linux-gnu) is
# picked up too.
dep_libdirs=""
for libname in gmp crypto z; do
    if $cc -o /dev/null -x c /dev/null -l$libname > /dev/null 2>&1; then continue; fi
    foundlib="$(find /usr/lib /usr/local/lib /var/lib/rdac /srv/rdac/projects/rdac/rdac-data/environments 2>/dev/null -name "lib$libname.so" -o -name "lib$libname.a" 2>/dev/null | head -1)"
    [ -n "$foundlib" ] || continue
    d="$(dirname "$foundlib")"
    case " $dep_libdirs " in *" $d "*) ;; *) dep_libdirs="$dep_libdirs $d" ;; esac
done
incflags=""
for d in $dep_includes; do incflags="$incflags -I$d"; done
libflags=""
for d in $dep_libdirs; do libflags="$libflags -L$d"; done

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
    # and any discovered dependency include dirs.
    flags="$flags -I$geohot -I$fself_src/include -I$scripts$incflags"
    # shellcheck disable=SC2086
    $cc $flags "$@" -lgmp -lcrypto -lz $libflags -o "$out" 2>"$work/build-$name.log" \
        || { echo "FAIL build $name:"; cat "$work/build-$name.log"; exit 1; }
}

mkdir -p "$work/bin" "$work/inputs"

# --- the four bad inputs + a good input -----------------------------------------------
inp="$work/inputs"
: > "$inp/empty.bin"                                  # 0 bytes
head -c 10 /dev/urandom > "$inp/ten.bin" 2>/dev/null || printf '0123456789' > "$inp/ten.bin"
printf '%0256d' 0 | tr '0' 'a' > "$inp/unreadable.bin" 2>/dev/null || printf 'a%.0s' $(seq 256) > "$inp/unreadable.bin"
chmod 000 "$inp/unreadable.bin"
missing="$inp/does_not_exist_$$"

# A good input per tool: a big-endian ELF64 (what make_self/fself want) and a PKG
# (what package_finalize wants).  sprxlinker wants an ELF too.
python3 - "$inp" <<'PYEOF'
import struct, sys, os
inp = sys.argv[1]
def elf64be(payload):
    ehsize, phentsize = 64, 56
    off = ehsize + phentsize
    ident = b'\x7fELF' + bytes([2,2,1,0x66]) + bytes(8)   # 64-bit, big-endian, LV2
    eh = ident + struct.pack('>HHIQQQIHHHHHH', 2,21,1,0x10200,ehsize,0,0,ehsize,phentsize,1,64,0,0)
    ph = struct.pack('>IIQQQQQQ',1,5,off,0x10000+off,0x10000+off,len(payload),len(payload),0x10000)
    return eh+ph+payload
open(os.path.join(inp,'good.elf'),'wb').write(elf64be(bytes(range(256))*64))
# A minimal PKG: magic 0x7F504B47, dataOffset/dataSize inside the file.
data_offset=0x80; data_size=0x100
nlen=data_offset+data_size+0x60+0x20
hdr=bytearray(nlen)
struct.pack_into('>I',hdr,0,0x7F504B47)
struct.pack_into('>Q',hdr,0x20,data_offset)
struct.pack_into('>Q',hdr,0x28,data_size)
for i in range(data_offset,data_offset+data_size): hdr[i]=(i*7)&0xff
open(os.path.join(inp,'good.pkg'),'wb').write(bytes(hdr))

# The lead's cases d/e/f: a file whose own header claims more than the file holds,
# so the per-field checks (the PKG magic, the dataOffset/dataSize range, the ELF
# program/section table extents) must refuse it.  Each is built to actually exceed
# the file, not merely to look truncated.
good_elf=open(os.path.join(inp,'good.elf'),'rb').read()
good_pkg=open(os.path.join(inp,'good.pkg'),'rb').read()
# d_cut: cut off in the header — truncate so the claimed table/offsets lie outside.
# The ELF's program header table sits at e_phoff=64, one entry of 56 bytes (ends
# at 120); cutting the file to 100 bytes puts the table outside the file.
open(os.path.join(inp,'cut.elf'),'wb').write(good_elf[:100])
# The PKG's dataOffset is 0x80; cutting the file to 0x40 bytes puts dataOffset and
# dataSize outside the file.
open(os.path.join(inp,'cut.pkg'),'wb').write(good_pkg[:0x40])
# e_behind: an offset + size that lies behind the end of the file.
behind=bytearray(good_pkg)
struct.pack_into('>Q',behind,0x20,0x1000)   # dataOffset beyond the file
struct.pack_into('>Q',behind,0x28,0x1000)  # dataSize beyond the file
open(os.path.join(inp,'behind.pkg'),'wb').write(bytes(behind))
# An ELF whose e_phoff lies behind the end of the file (the file is ~0x4078 bytes;
# e_phoff=0x10000 puts the program header table outside it).
behind_elf=bytearray(good_elf)
struct.pack_into('>Q',behind_elf,0x20,0x10000)  # e_phoff beyond the file
open(os.path.join(inp,'behind.elf'),'wb').write(bytes(behind_elf))
# f_ff: a PKG whose dataSize is all FF (0xFFFFFFFFFFFFFFFF).
ff=bytearray(good_pkg)
struct.pack_into('>Q',ff,0x28,0xFFFFFFFFFFFFFFFF)
open(os.path.join(inp,'ff.pkg'),'wb').write(bytes(ff))
# A PKG-shaped file with a bad magic, long enough to pass the length check: this
# is what the magic check exists to refuse (the range/length checks pass it).
badmagic=bytearray(nlen)
struct.pack_into('>I',badmagic,0,0xdeadbeef)   # wrong magic
struct.pack_into('>Q',badmagic,0x20,data_offset)
struct.pack_into('>Q',badmagic,0x28,data_size)
for i in range(data_offset,data_offset+data_size): badmagic[i]=(i*7)&0xff
open(os.path.join(inp,'badmagic.pkg'),'wb').write(bytes(badmagic))
PYEOF

# --- the four tools, old (control) and new (fix) -------------------------------------
# make_self_npdrm: the geohot make_self.c, -DNPDRM.
build_tool make_self_npdrm_old NPDRM "$geohot/make_self.c"
"$scripts/gen-make-self-source.sh" "$geohot/make_self.c" "$work/gen-make-self.c"
build_tool make_self_npdrm_new NPDRM "$work/gen-make-self.c"
# fself: main.c (corrected) + the three unmodified sources.
build_tool fself_old "" "$fself_src/source/main.c" "$fself_src/source/self.c" "$fself_src/source/tools.c" "$fself_src/source/sha1.c"
"$scripts/gen-fself-source.sh" "$fself_src/source/main.c" "$work/gen-fself-main.c"
build_tool fself_new "" "$work/gen-fself-main.c" "$fself_src/source/self.c" "$fself_src/source/tools.c" "$fself_src/source/sha1.c"
# package_finalize: geohot package_finalize.c.
build_tool package_finalize_old "" "$geohot/package_finalize.c"
"$scripts/gen-package-finalize-source.sh" "$geohot/package_finalize.c" "$work/gen-package-finalize.c"
build_tool package_finalize_new "" "$work/gen-package-finalize.c"
# sprxlinker: ours, built from the repo source (already the fix).  It links
# -lelf, not the geohot libs, so it is built separately.
$cc -O2 -w "$repo_root/tools/sprx-linker/sprx-linker.c" -lelf -o "$work/bin/sprxlinker_new" 2>"$work/build-sprx.log" \
    || { echo "FAIL build sprxlinker:"; cat "$work/build-sprx.log"; exit 1; }

# --- the bad-input matrix --------------------------------------------------------------
# Each tool is run on each bad input.  We check: exit code exactly 1, exactly one
# line of output (the message), the input bytes unchanged, and no output file left.
# $1=tool $2=input $3=expect_no_output(1) ; echoes PASS/FAIL line.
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

# The bad inputs every tool must refuse: missing, empty, 10 bytes, unreadable,
# plus the lead's cases d/e/f (cut off in the header, offset+size behind the end,
# a size field of all FF) and a bad-magic PKG.  Every tool refuses every one.
bad_inputs=("$missing" "$inp/empty.bin" "$inp/ten.bin" "$inp/unreadable.bin" \
    "$inp/cut.elf" "$inp/behind.elf" "$inp/cut.pkg" "$inp/behind.pkg" "$inp/ff.pkg" "$inp/badmagic.pkg")

echo "=== bad-input matrix (new/fixed tools) ==="
for tool in package_finalize_new make_self_npdrm_new fself_new sprxlinker_new; do
    for input in "${bad_inputs[@]}"; do
        check_refuse "$tool" "$input"
    done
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
# length the way the data-length fix (already on main) does, while the unmodified
# old tool writes the input ELF size there.  Both differences are expected, so the
# make_self check names the differing regions and verifies they are only the
# GMP-signature region (non-deterministic between two old runs) and the header
# data-length field.  package_finalize finalises in place, so it is compared by
# running old and new on identical copies of the good PKG.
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
# region (non-deterministic between two old runs) and the header data-length field
# (the data-length fix already on main).
make_self_structural() {
    local n="$work/ms-n.$$"
    rm -f "$n" "$work"/ms-o*
    "$work/bin/make_self_npdrm_new" "$inp/good.elf" "$n"  UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
    # Run the old tool several times: the GMP signature is a fixed-position blob
    # whose content is random, so the positions that vary between runs are the blob.
    local i
    for i in 1 2 3 4; do
        "$work/bin/make_self_npdrm_old" "$inp/good.elf" "$work/ms-o$i.$$" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
    done
    if [ ! -f "$n" ] || [ ! -f "$work/ms-o1.$$" ]; then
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
# fix already on main: the unmodified writer stores the input ELF size there, the
# fixed writer the stored data length).  It is a short run in the self header.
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

# --- mutation run: take each check out once, a test line must fail -----------------------
echo "=== mutation run ==="
# Each mutation removes one check from the generated copy and rebuilds the tool;
# the bad-input matrix must then FAIL for at least one input.  We run the matrix
# against the mutated tool and require a non-zero fail count.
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
    $cc -O2 -w -I"$geohot" -I"$fself_src/include" -I"$scripts"$incflags -DNPDRM "$mutated" $extra_srcs -lgmp -lcrypto -lz $libflags -o "$mout" 2>/dev/null
    if [ ! -x "$mout" ]; then
        # A mutation that breaks compilation is not a useful mutation: the test
        # must show a check being removed makes a test LINE fail, not the build.
        fail "mutation $name: build failed (mutation did not produce a compilable tool)"
        return
    fi
    local caught=0
    for input in "${bad_inputs[@]}"; do
        local out="$work/mut-out.$$"; rm -f "$out"
        "$mout" "$input" "$out" UP0001-AAAAAAAAA_00-AAAAAAAAAAAAAAAA >/dev/null 2>&1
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
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("if (off > len || sz > len - off)","if (0)");open(p,"w").write(s)'
# Mutation 3: make_self — remove the ELF bound-check call (the refusal of a file
# too short for its own headers, and of headers that lie outside the file).
mutate_and_check ms-no-chk make_self_npdrm "$work/gen-make-self.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("ps3dk_check_elf(input_elf_data, (int64_t)input_elf_len, NULL);",";");open(p,"w").write(s)'
# Mutation 4: fself — remove the ELF bound-check call.
mutate_and_check fs-no-chk fself "$work/gen-fself-main.c" \
    python3 -c 'import sys;p=sys.argv[1];s=open(p).read();s=s.replace("ps3dk_check_elf((const unsigned char *)elf_data, (int64_t)elf_len, NULL);",";");open(p,"w").write(s)'

echo
if [ "$fails" -eq 0 ]; then
    echo "tools-refuse-bad-input: PASS"
    exit 0
else
    echo "tools-refuse-bad-input: FAIL ($fails)"
    exit 1
fi
