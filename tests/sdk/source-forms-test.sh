#!/usr/bin/env bash
# Source forms that programs for the platform use and that did not compile:
#   - exitspawn() with main's char **argv, with const char ** and with NULL;
#   - macros named BLOCK_SIZE, MAX_LINES ... before <cell/gcm.h>;
#   - the sysutil callback functions from <cell/resc.h> and <PSGL/psgl.h>;
#   - vec_uint4 from <cell/spurs.h> on the PPU;
#   - std::memalign from <cstdlib> on the SPU;
#   - ".long .f,.TOC.@tocbase32" in hand-written descriptors.
# PPU cases run for ILP32 and LP64, in C and C++98/C++17 where they apply.
# Control: a wrong argument for exitspawn must be refused in C and C++.
#
# Skips without PS3DEV.
# usage: source-forms-test.sh [--ps3dev DIR] [--include DIR]... [--spu-include DIR]...
set -u
ps3dev="${PS3DEV:-}"; ppu_inc=(); spu_inc=()
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) ppu_inc+=("-I$2"); shift 2 ;;
        --spu-include) spu_inc+=("-I$2"); shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]... [--spu-include DIR]..." >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "source-forms: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
ps3dk="${PS3DK:-$ps3dev/ps3dk}"
tool() { if [ -x "$ps3dev/$1" ]; then echo "$ps3dev/$1"; elif [ -x "$ps3dev/$1.exe" ]; then echo "$ps3dev/$1.exe"; fi; }
ppu_cc=$(tool ppu/bin/powerpc64-ps3-elf-gcc); ppu_cxx=$(tool ppu/bin/powerpc64-ps3-elf-g++)
objdump=$(tool ppu/bin/powerpc64-ps3-elf-objdump); spu_cxx=$(tool spu/bin/spu-elf-g++)
for t in "$ppu_cc" "$ppu_cxx" "$objdump" "$spu_cxx"; do
    [ -n "$t" ] || { echo "source-forms: FAIL: a compiler is missing under $ps3dev"; exit 1; }
done
ppu_inc+=("-I$ps3dk/ppu/include"); spu_inc+=("-I$ps3dk/spu/include")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "source-forms: FAIL: $1"; [ -z "${2:-}" ] || grep -m3 -i 'error' "$2" | sed 's/^/    /'; status=1; }
ok() { echo "source-forms: ok   $1"; }

cat > "$work/spawn.c" <<'EOF'
#include <stddef.h>
#include <sys/process.h>
int main(int argc, char **argv)
{
    const char *fixed[] = { "a", NULL };
    char *const keep[] = { argv[0], NULL };
    if (argc == 1) exitspawn(argv[0], &argv[1], NULL, 0, 0, 1001, SYS_PROCESS_PRIMARY_STACK_SIZE_64K);
    if (argc == 2) exitspawn(argv[0], fixed, fixed, 0, 0, 1001, SYS_PROCESS_PRIMARY_STACK_SIZE_64K);
    if (argc == 3) exitspawn(argv[0], (const char **)argv, argv, 0, 0, 1001, SYS_PROCESS_PRIMARY_STACK_SIZE_64K);
    if (argc == 4) exitspawn(argv[0], keep, NULL, 0, 0, 1001, SYS_PROCESS_PRIMARY_STACK_SIZE_64K);
    exitspawn(argv[0], NULL, NULL, 0, 0, 1001, SYS_PROCESS_PRIMARY_STACK_SIZE_64K);
    return 0;
}
EOF
cat > "$work/spawnbad.c" <<'EOF'
#include <stddef.h>
#include <sys/process.h>
int main(int argc, char **argv) { exitspawn(argv[0], &argc, NULL, 0, 0, 1001, 0); return 0; }
EOF
cat > "$work/macros.c" <<'EOF'
#define BLOCK_SIZE      16
#define SURFACE_MAX_DIM 1
#define MIN_PITCH       1
#define MAX_PITCH       2
#define MAX_ROWS        3
#define MAX_LINES       4
#include <cell/gcm.h>
int x = BLOCK_SIZE;
EOF
for h in cell/resc.h PSGL/psgl.h; do
    printf '#include <%s>\nstatic void cb(uint64_t s, uint64_t p, void *u) { (void)s; (void)p; (void)u; }\nint f(void) { return cellSysutilRegisterCallback(1, cb, 0); }\n' \
        "$h" > "$work/cb_$(basename "$h" .h).c"
done
cat > "$work/vec.c" <<'EOF'
#include <cell/spurs.h>
union arg { vec_uint4 v; uint32_t u[4]; };
int s[sizeof(union arg) == 16 ? 1 : -1];
EOF
for abi in "" -mlp64; do
    for unit in spawn macros cb_resc cb_psgl vec; do
        for std in -std=gnu11 -std=gnu++98 -std=c++17; do
            drv="$ppu_cxx"; lang=c++; [ $std = -std=gnu11 ] && { drv="$ppu_cc"; lang=c; }
            PS3DK="$ps3dk" "$drv" $abi -x $lang $std -Wall -Werror "${ppu_inc[@]}" -c "$work/$unit.c" \
                -o "$work/o.o" 2> "$work/err" || fail "$unit $std ${abi:-ilp32}" "$work/err"
        done
    done
    for std in -std=gnu11 -std=c++17; do
        drv="$ppu_cxx"; lang=c++; [ $std = -std=gnu11 ] && { drv="$ppu_cc"; lang=c; }
        PS3DK="$ps3dk" "$drv" $abi -x $lang $std "${ppu_inc[@]}" -c "$work/spawnbad.c" -o "$work/o.o" 2> "$work/err"
        [ $? -eq 1 ] && grep -qE 'error: .*(incompatible|cannot convert|invalid conversion)' "$work/err" \
            || fail "control: int * was accepted for argv, $std ${abi:-ilp32}" "$work/err"
    done
done
[ $status -eq 0 ] && ok "PPU forms compile in C, C++98 and C++17, both data models"

printf '#include <cstdlib>\nvoid *f() { return std::memalign(128, 64); }\n' > "$work/mem.cpp"
for std in -std=gnu++98 -std=c++17; do
    if PS3DK="$ps3dk" "$spu_cxx" $std -Wall -Werror "${spu_inc[@]}" -c "$work/mem.cpp" -o "$work/o.o" 2> "$work/err"; then
        ok "SPU std::memalign $std"
    else
        fail "SPU std::memalign $std" "$work/err"
    fi
done

printf '\t.section ".opd","aw"\n\t.align 2\nf:\t.long .f,.TOC.@tocbase32\n\t.text\n.f:\tblr\n' > "$work/opd.s"
for abi in "" -mlp64; do
    name=".TOC.@tocbase32${abi:+ ($abi)}"
    # shellcheck disable=SC2086   # no argument for the default ABI
    if "$ppu_cc" $abi -c "$work/opd.s" -o "$work/opd.o" 2> "$work/err"; then
        if "$objdump" -r "$work/opd.o" | grep -qE '^0*4 R_PPC64_ADDR32 +\.TOC\.'; then
            ok "$name is the 32-bit TOC base"
        else
            fail "$name has the wrong relocation"; "$objdump" -r "$work/opd.o" | sed 's/^/    /'
        fi
    else
        fail "$name is refused" "$work/err"
    fi
done
[ $status -eq 0 ] && echo "source-forms: PASS" || echo "source-forms: FAIL"
exit $status
