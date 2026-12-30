#!/usr/bin/env bash
# gcc -mprx: one command makes a module, its stub archives, or only the
# archives.  Compares with the module the separate steps make.
#
# usage: prx-driver-test.sh [--ps3dev DIR] [--prx-gen FILE] [--specs FILE]
#   --prx-gen  use this prx-gen instead of the installed one
#   --specs    driver specs to add, for a compiler without the option
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; gen=; extra=()
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --prx-gen) gen="$2"; shift 2 ;;
        --specs) extra=("-specs=$2"); shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--prx-gen FILE] [--specs FILE]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "prx-driver: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
[ -z "$gen" ] || extra+=("-B$(cd "$(dirname "$gen")" && pwd -P)/")
[ -n "$gen" ] || gen="$ps3dev/bin/prx-gen"
bin="$ps3dev/ppu/bin/powerpc64-ps3-elf"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1
bad=0
ok()   { echo "prx-driver: ok   $1"; }
fail() { echo "prx-driver: FAIL $1"; [ ! -s log ] || cat log; bad=1; }

cat > a.c <<'C'
#include <sys/prx.h>
#include <sys/moduleexport.h>
SYS_MODULE_INFO(drivermod, 0, 1, 0);
SYS_MODULE_START(st);
SYS_LIB_DECLARE(liba, SYS_LIB_AUTO_EXPORT);
SYS_LIB_DECLARE(libb, SYS_LIB_AUTO_EXPORT);
SYS_LIB_EXPORT(fa, liba);
SYS_LIB_EXPORT_VAR(va, liba);
SYS_LIB_EXPORT(fb, libb);
#ifdef OTHER
extern int other(void);
#else
static int other(void) { return 4; }
#endif
int va = 7;
int fa(void) { return va; }
int fb(void) { return other(); }
int st(size_t args, void *argp) { (void)args; (void)argp; return SYS_PRX_RESIDENT; }
C
cat > c.cpp <<'C'
#include <sys/prx.h>
#include <sys/moduleexport.h>
SYS_MODULE_INFO(cxxmod, 0, 1, 0);
SYS_LIB_DECLARE(libc1, SYS_LIB_AUTO_EXPORT);
SYS_LIB_EXPORT(fc, libc1);
extern "C" int opaque(int);
struct S { int v; S(int x) : v(opaque(x)) {} ~S() { v = 0; } };
static S object(5);
extern "C" int fc(void) { return object.v; }
extern "C" __attribute__((noipa)) int opaque(int x) { return x; }
C
printf 'int main(void) { return 0; }\n' > m.c

defined() { "$bin-nm" --defined-only "$1" 2>/dev/null | awk '{print $3}' | grep -c "^\.\?$2\$"; }

for abi in "" -mlp64; do
    n=${abi:-ilp32}; n=${n#-m}
    gcc() { "$bin-gcc" $abi "${extra[@]}" -O2 -Wall -Wextra -Werror -I"$root/sdk/include" "$@" > log 2>&1; }
    mkdir "$n" && cp a.c c.cpp m.c "$n" && cd "$n" || exit 1
    : > log

    if gcc -c a.c && gcc -mprx a.o -o one.prx && "$gen" check one.prx > log 2>&1
    then ok "a module ($n)"; else fail "a module ($n)"; fi
    [ -z "$(ls ./*_stub.a 2>/dev/null)" ] && ok "no archives without -zgenstub ($n)" || fail "archives without -zgenstub ($n)"

    if gcc -mprx -zgenprx -zgenstub -zlevel=all a.o -o two.prx && cmp -s one.prx two.prx &&
       [ "$(defined liba_stub.a fa)" -ge 1 ] && [ "$(defined liba_stub.a fb)" = 0 ] &&
       [ "$(defined libb_stub.a fb)" -ge 1 ]
    then ok "the module and one archive per library ($n)"; else fail "the module and its archives ($n)"; fi

    # The output stem identifies a possible stale archive, even with -o in
    # another directory. Stub archives are always written in the working directory.
    mkdir empty; cd empty || exit 1
    mkdir out
    cat > plain.c <<'C'
#include <sys/prx.h>
SYS_MODULE_INFO(plain, 0, 1, 0);
SYS_MODULE_START(st);
int st(size_t n, void *p) { (void)n; (void)p; return SYS_PRX_RESIDENT; }
C
    if gcc -c plain.c && gcc -mprx -zgenprx -zgenstub plain.o -o out/liba.prx &&
       [ -f out/liba.prx ] && [ ! -e liba_stub.a ] &&
       [ "$(grep -c 'no stub' log)" = 1 ] && ! grep -q 'Old archive' log &&
       "$gen" check out/liba.prx >> log 2>&1
    then ok "module without a library ($n)"; else fail "module without a library ($n)"; fi
    if gcc -mprx -zgenstub plain.o -o only.prx; then fail "no library for a stub accepted ($n)"
    elif [ ! -e only.prx ] && grep -q 'module exports no library' log; then ok "no library for a stub refused ($n)"
    else fail "wrong error for a stub without a library ($n)"; fi
    if gcc -mprx -zgenprx -zgenstub ../a.o -o out/liba.prx &&
       cp liba_stub.a saved.a && cp libb_stub.a saved.b &&
       gcc -mprx -zgenprx -zgenstub plain.o -o out/liba.prx &&
       [ "$(grep -c 'no stub' log)" = 1 ] && grep -q 'no stub.*Old archive liba_stub\.a' log &&
       ! grep -q 'libb_stub' log && cmp saved.a liba_stub.a && cmp saved.b libb_stub.a
    then ok "old archive named and kept ($n)"; else fail "old archive named and kept ($n)"; fi
    cd ..; : > log

    mkdir stubs; cp a.c stubs; cd stubs || exit 1; : > log
    if gcc -DOTHER -c a.c && gcc -mprx -zgenstub a.o -o none.prx && [ ! -e none.prx ] && [ -f liba_stub.a ]
    then ok "archives alone, with an undefined symbol ($n)"; else fail "archives alone ($n)"; fi
    if gcc -DOTHER -mprx a.o -o none.prx; then fail "a module with an undefined symbol was accepted ($n)"
    elif [ -e none.prx ]; then fail "a failed link left a module ($n)"
    elif grep -q "undefined reference" log; then ok "refused: an undefined symbol ($n)"
    else fail "wrong message for an undefined symbol ($n)"; fi
    cd ..; : > log

    if "$bin-g++" $abi "${extra[@]}" -O2 -I"$root/sdk/include" -c c.cpp -o c.o > log 2>&1 &&
       "$bin-g++" $abi "${extra[@]}" -mprx-with-runtime c.o -o cxx.prx > log 2>&1 &&
       "$gen" check cxx.prx > log 2>&1 && [ "$(wc -c < cxx.prx)" -gt "$(wc -c < one.prx)" ] &&
       grep -q "func 4 var 1" log
    then ok "a module with constructors ($n)"; else fail "a module with constructors ($n)"; fi
    if "$bin-g++" $abi "${extra[@]}" -mprx-with-runtime c.o -o cxx.prx > log 2>&1 && ! grep -q "nothing runs them" log &&
       "$bin-gcc" $abi "${extra[@]}" -mprx a.o -o one.prx > log 2>&1 && ! grep -q "nothing runs them" log &&
       "$bin-g++" $abi "${extra[@]}" -mprx c.o -o plain.prx > log 2>&1 && grep -q "nothing runs them" log
    then ok "warned: constructors that nothing runs ($n)"; else fail "the warning about constructors ($n)"; fi

    if gcc m.c -o m.elf && "$bin-readelf" -h m.elf | grep -q "EXEC"
    then ok "a program is linked as before ($n)"; else fail "a program ($n)"; fi
    cd ..
done
[ "$(ls -d "${TMPDIR:-/tmp}"/prx-gen-link-* 2>/dev/null | wc -l)" = 0 ] && ok "no temporary folder is left" || fail "a temporary folder is left"

[ $bad -eq 0 ] && echo "PASS: prx-driver-test" || { echo "FAIL: prx-driver-test"; exit 1; }
