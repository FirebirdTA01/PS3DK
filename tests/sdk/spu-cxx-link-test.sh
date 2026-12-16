#!/usr/bin/env bash
# Ordinary SPU C++ programs link with the plain driver: no extra flags, no
# undefined symbols.  From v0.36.0 to v0.38.0 the SPU libstdc++ needed
# getentropy, which no SPU library defines, so any use of std::string failed;
# and the compiler left the label off inheritance thunks, so classes with
# several or virtual bases failed below -O2.
# No iostream case: such a program does not fit the 256 KB local store.
#
# usage: spu-cxx-link-test.sh [--ps3dev DIR] [--libdir DIR]
#   --libdir  directory with another libstdc++.a to link against
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"; libdir=
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --libdir) libdir="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--libdir DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-cxx-link: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
cxx="$ps3dev/spu/bin/spu-elf-g++"
{ [ -x "$cxx" ] || [ -x "$cxx.exe" ]; } || { echo "spu-cxx-link: FAIL: no SPU C++ compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1
status=0

# program NAME: source on stdin
program() {
    cat > "$1.cpp"
    for opt in -O0 -O1 -Os -O2; do
        if "$cxx" $opt ${libdir:+-L"$libdir"} "$1.cpp" -o "$1.elf" 2> "$1.err"; then
            echo "spu-cxx-link: ok   $1 $opt"
        else
            echo "spu-cxx-link: FAIL $1 $opt"
            grep -E 'undefined|error|overflow' "$1.err" | sed 's/.*undefined/    undefined/' | sort -u | head -5
            status=1
        fi
    done
}

program virtual_delete <<'S'
struct Base { virtual ~Base() {} virtual int f() = 0; };
struct Derived : Base { int f() { return 1; } };
int main() { Base *b = new Derived; int r = b->f(); delete b; return r; }
S
program string <<'S'
#include <string>
int main(int, char **argv) { std::string s(argv[0]); s += "x"; return s.size(); }
S
program containers <<'S'
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
int main(int argc, char **)
{
    std::vector<std::string> v(argc, "a");
    std::map<std::string, int> m;
    for (const auto &s : v) ++m[s];
    try { return v.at(argc) == "a"; }
    catch (const std::out_of_range &) { return m.size(); }
}
S
program inheritance <<'S'
struct A { virtual ~A(); int a; virtual int f(); };
struct B { virtual ~B(); int b; virtual int g(); };
struct C : A, B { ~C(); int f(); int g(); };
struct V : virtual A { ~V(); int f(); };
A::~A() {} B::~B() {} C::~C() {} V::~V() {}
int A::f() { return 1; } int B::g() { return 2; }
int C::f() { return 3; } int C::g() { return 4; } int V::f() { return 5; }
__attribute__((noinline)) int use(A *a, B *b) { return a->f() * 10 + b->g(); }
int main() { C c; V v; return use(&c, &c) + use(&v, &c); }
S
program random <<'S'
#include <random>
int main() { std::random_device d; std::mt19937 g(d()); return g() & 1; }
S

# <stdint.h> alone defines size_t
program stdint_size_t <<'S'
#include <stdint.h>
size_t n;
int main() { return n; }
S

# -Ttext ADDR moves the whole program: nothing may be loaded below ADDR (a
# SPURS task is linked with -Ttext 0x3000).  Without it, a program starts at 0.
readelf="$ps3dev/spu/bin/spu-elf-readelf"
lowest() { # ELF -> the lowest load address with file content
    "$readelf" -lW "$1" | awk '$1=="LOAD" && $5!="0x00000" {print $3}' | sort | head -1
}
for at in 0x3000 ''; do
    want=$(printf '0x%08x' "${at:-0}")
    if ! "$cxx" -O2 ${at:+-Ttext $at} virtual_delete.cpp -o ttext.elf 2> ttext.err; then
        echo "spu-cxx-link: FAIL ttext ${at:-none} does not link"; head -3 ttext.err; status=1
    elif [ "$(lowest ttext.elf)" = "$want" ]; then
        echo "spu-cxx-link: ok   -Ttext ${at:-not given}: the program starts at $want"
    else
        echo "spu-cxx-link: FAIL -Ttext ${at:-not given}: the program starts at $(lowest ttext.elf), not $want"; status=1
    fi
done

# The startup code reads the constructors from .ctors: a program with one has
# the two end marks and its entry there (12 bytes), and none in .init_array.
cat > ctor.cpp <<'S'
extern "C" int getpid();
int v; struct C { C() { v = getpid(); } }; static C c;
int main() { return v; }
S
"$cxx" -O2 -c ctor.cpp -o ctor.o && "$cxx" ctor.o -Wl,--defsym,getpid=main -o ctor.elf || status=1
sizes=$("$readelf" -SW ctor.elf | sed 's/^ *\[ *[0-9]*\] *//' | awk '$1==".ctors"||$1==".init_array" {print $1, $5}' | tr '\n' ' ')
case "$sizes" in
    *.init_array*) echo "spu-cxx-link: FAIL static constructors are in .init_array, which nothing runs ($sizes)"; status=1 ;;
    *00000c*) echo "spu-cxx-link: ok   static constructors are in .ctors" ;;
    *) echo "spu-cxx-link: FAIL no constructor in .ctors ($sizes)"; status=1 ;;
esac

# A return from main ends in _exit: an SPU thread leaves through LV2, a Raw
# SPU stops with code 0.  Neither has the C library's stop 0x2000.
objdump="$ps3dev/spu/bin/spu-elf-objdump"
for mode in thread raw; do
    flag=; [ $mode = raw ] && flag=-mraw
    echo 'int main() { return 3; }' > ret.cpp
    if ! "$cxx" -O2 $flag ret.cpp -o ret.elf 2> ret.err; then
        echo "spu-cxx-link: FAIL return from main ($mode) does not link"; head -3 ret.err; status=1; continue
    fi
    stops=$("$objdump" -d ret.elf | awk '$6=="stop" {print $2 $3 $4 $5}' | sort -u | tr '\n' ' ')
    case "$mode:$stops" in
        *00002000*) echo "spu-cxx-link: FAIL return from main ($mode) ends with stop 0x2000"; status=1 ;;
        thread:*00000102*|raw:*00000000*) echo "spu-cxx-link: ok   return from main ($mode)" ;;
        *) echo "spu-cxx-link: FAIL return from main ($mode): stops $stops"; status=1 ;;
    esac
done

[ $status -eq 0 ] && echo "PASS: spu-cxx-link-test" || echo "FAIL: spu-cxx-link-test"
exit $status
