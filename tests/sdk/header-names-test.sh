#!/usr/bin/env bash
# Compile-time verification for the 2026-12-16 missing-name sweep: every name
# the sweep added or changed is pinned to its value, as C99, C++98 and C++17
# across ILP32 and LP64, under -Wall -Wextra -Werror.
#
# The names live in one table, tests/sdk/header-names.tsv (header, name, value,
# width).  This driver writes one small compile unit per header into its work
# folder; each unit includes ONLY that header and pins the names the table lists
# under it, so a name pinned under the wrong header fails to compile.  The
# headers are the PPU ones (some pull the PPU thread and socket surface), so
# this runs against the PPU compiler only.
#
# refused() compiles a file and wants a diagnostic: exit status 1, an error line
# and no object.  A compiler that is missing or crashes proves nothing.
#
# Self-check: three planted breakages must fail the compile — a name whose
# value is wrong, a name the headers do not define, and a name listed under
# the wrong header.  Without the sweep's headers the units do not compile
# either; that check needs the old headers, so it runs only when --old-include
# points at them.  Each unit that the new headers compile must then be refused.
#
# usage: header-names-test.sh [--ps3dev DIR] [--include DIR]... [--old-include DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; incs=(); old_inc=""
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) incs+=("-I$2"); shift 2 ;;
        --old-include) old_inc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]... [--old-include DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "header-names: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
find_tool() {
    local sub="$1" base="$2" cand
    for cand in "$ps3dev/$sub/bin/$base" "$ps3dev/$sub/bin/$base.exe"; do
        [ -x "$cand" ] && { printf '%s' "$cand"; return 0; }
    done
    return 1
}
cc=$(find_tool ppu powerpc64-ps3-elf-gcc) || { echo "header-names: FAIL: no powerpc64-ps3-elf-gcc under $ps3dev"; exit 1; }
cxx=$(find_tool ppu powerpc64-ps3-elf-g++) || { echo "header-names: FAIL: no powerpc64-ps3-elf-g++ under $ps3dev"; exit 1; }
if [ ${#incs[@]} -eq 0 ]; then
    incs=("-I$root/sdk/include")
fi
table="$root/tests/sdk/header-names.tsv"
[ -f "$table" ] || { echo "header-names: FAIL: no $table"; exit 1; }
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "header-names: FAIL: $*"; status=1; }
ok() { echo "header-names: ok   $*"; }

# ---- the table -> one compile unit per header, in the work folder ----------
# A unit is: #include <header>, then one static assertion per name the table
# lists under that header.  Width 32 compares as unsigned int, width 64 as
# unsigned long long, so signed error codes and 64-bit keys compare without
# sign-compare or conversion warnings.  Units are written to $work/units/<n>.c
# with a .h marker next to each so the driver knows which header it includes.
mkdir -p "$work/units"
python3 -I - "$table" "$work/units" <<'PY'
import sys, os, re
table, outdir = sys.argv[1], sys.argv[2]
units = {}          # header -> list of (name, value, width)
order = []          # headers in first-seen order
for line in open(table, encoding='utf-8'):
    line = line.rstrip('\n')
    if not line or line.startswith('#'):
        continue
    parts = line.split('\t')
    if len(parts) != 4:
        sys.stderr.write("header-names: bad table row: %r\n" % line); sys.exit(1)
    header, name, value, width = parts
    if width not in ('32', '64'):
        sys.stderr.write("header-names: bad width %r for %s\n" % (width, name)); sys.exit(1)
    if header not in units:
        order.append(header)
    units.setdefault(header, []).append((name, value, width))

def pin(name, value, width):
    cast = 'unsigned long long' if width == '64' else 'unsigned int'
    return ('extern char pin_%s[((%s)(%s) == (%s)(%s)) ? 1 : -1];'
            % (name, cast, name, cast, value))

for i, header in enumerate(order):
    path = os.path.join(outdir, 'u%03d.c' % i)
    with open(path, 'w', encoding='utf-8') as f:
        f.write('#include <%s>\n' % header)
        for name, value, width in units[header]:
            f.write(pin(name, value, width) + '\n')
    # sidecar recording which header this unit includes, for the controls
    with open(os.path.join(outdir, 'u%03d.h' % i), 'w', encoding='utf-8') as f:
        f.write(header + '\n')
sys.stderr.write("header-names: table read: %d headers, %d names\n"
                 % (len(order), sum(len(v) for v in units.values())))
PY
[ $? -eq 0 ] || { echo "header-names: FAIL: table parse"; exit 1; }

# ---- compile every unit: C99, C++98, C++17 x ILP32, LP64 -----------------
n_units=$(ls "$work"/units/u*.c 2>/dev/null | wc -l)
if [ "$n_units" -eq 0 ]; then
    fail "no compile units were generated from $table"
else
    for lang in c c++; do
        if [ "$lang" = c ]; then
            drv="$cc"; stds="-std=c99"
        else
            drv="$cxx"; stds="-std=c++98 -std=c++17"
        fi
        for std in $stds; do
            for abi in "" -mlp64; do
                abi_name="${abi:-ilp32}"
                label="ppu $lang $std $abi_name"
                log="$work/${lang}_${std#-std=}_${abi_name}.log"
                bad=""
                for u in "$work"/units/u*.c; do
                    obj="$work/$(basename "$u" .c)_${lang}_${std#-std=}_${abi_name}.o"
                    if ! "$drv" -x "$lang" "$std" $abi -Wall -Wextra -Werror "${incs[@]}" \
                            -c "$u" -o "$obj" 2>> "$log"; then
                        bad="$bad $(basename "$u" .c)"
                    fi
                done
                if [ -z "$bad" ]; then
                    ok "$label ($n_units units)"
                else
                    first_err=$(grep -m1 -E 'error:' "$log" || head -n 1 "$log")
                    fail "$label: $first_err"
                fi
                rm -f "$work"/u*_"${lang}_${std#-std=}_${abi_name}".o
            done
        done
    done
fi

refused() { # <file> <expected part of the error> [include option]...
    local src="$1" want="$2" rc; shift 2
    rm -f "$work/refused.o"
    "$cc" -x c -std=c99 -Wall -Wextra -Werror "$@" -c "$src" -o "$work/refused.o" 2> "$work/refused.err"
    rc=$?
    [ $rc -eq 1 ] && [ ! -e "$work/refused.o" ] || return 1
    grep -q 'internal compiler error' "$work/refused.err" && return 1
    grep -E 'error:' "$work/refused.err" | grep -qE "$want"
}

# ---- self-check: a wrong value must fail the compile ----
probe="$work/wrong_value.c"
{
    echo '#include <cell/http/error.h>'
    echo 'extern char wrong_value_probe[((unsigned long long)(CELL_HTTPS_ERROR_CERTIFICATE_LOAD) == (unsigned long long)(0x80710a02)) ? 1 : -1];'
} > "$probe"
if refused "$probe" "wrong_value_probe.*negative" "${incs[@]}"; then
    ok "self-check: a wrong value fails the compile"
else
    fail "self-check: a wrong value did not fail the compile"
fi

# ---- self-check: an undefined name must fail the compile ----
probe="$work/undefined_name.c"
{
    echo '#include <cell/http/error.h>'
    echo 'extern char undefined_name_probe[((unsigned long long)(CELL_HTTPS_ERROR_TOTALLY_UNDEFINED) == 0) ? 1 : -1];'
} > "$probe"
if refused "$probe" "CELL_HTTPS_ERROR_TOTALLY_UNDEFINED.*undeclared" "${incs[@]}"; then
    ok "self-check: an undefined name fails the compile"
else
    fail "self-check: an undefined name did not fail the compile"
fi

# ---- self-check: a name listed under the wrong header must fail -----------
# Take a name the table pins under one header and pin it in a unit that
# includes a DIFFERENT header; if that header does not define the name, the
# compile must fail.  Pick the first table name whose header is not
# cell/http/error.h, and assert it against a unit that includes only
# cell/http/error.h (which does not define it).
wrong_header_probe="$work/wrong_header.c"
wrong_name=$(awk -F'\t' '$1 != "cell/http/error.h" && $1 !~ /^#/ { print $2; exit }' "$table")
if [ -n "$wrong_name" ]; then
    {
        echo '#include <cell/http/error.h>'
        echo "extern char wrong_header_probe[((unsigned long long)($wrong_name) == 0) ? 1 : -1];"
    } > "$wrong_header_probe"
    if refused "$wrong_header_probe" "$wrong_name.*undeclared" "${incs[@]}"; then
        ok "self-check: a name under the wrong header fails the compile ($wrong_name)"
    else
        fail "self-check: a name under the wrong header did not fail the compile ($wrong_name)"
    fi
else
    fail "self-check: could not pick a name for the wrong-header control"
fi

# ---- optional: against the pre-sweep headers the units must not compile ----
if [ -n "$old_inc" ]; then
    n_old=0
    for u in "$work"/units/u*.c; do
        header=$(cat "${u%.c}.h")
        # the same command must accept the unit with the new headers
        "$cc" -x c -std=c99 -Wall -Wextra -Werror "${incs[@]}" -c "$u" -o "$work/new.o" 2> "$work/new.err" \
            || { fail "old headers: control: the new <$header> does not compile"; continue; }
        if refused "$u" . -I"$old_inc"; then
            n_old=$((n_old + 1))
        else
            fail "old headers: no diagnostic for the old <$header>"
        fi
    done
    [ $n_old -eq "$n_units" ] && ok "old headers: all $n_units units are refused; the new headers compile them"
fi

[ "$status" -eq 0 ] && echo "PASS: header-names-test"
exit $status
