#!/usr/bin/env bash
# Small SPU C++ programs stay small.  The local store is 256 KB, and up to
# v0.38.0 one function-local static or one `new` linked about 150 KB of
# exception runtime, with the symbol demangler and the string library.
#
# usage: spu-cxx-size-test.sh [--ps3dev DIR] [--libdir DIR]
#   --libdir  another directory to search for libraries
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"; lib=()
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --libdir) lib=(-L"$2"); shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--libdir DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-cxx-size: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
bin="$ps3dev/spu/bin/spu-elf"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
bad=0

cat > "$work/static.cpp" <<'CPP'
struct S { int a; S(); };
S::S() : a(3) {}
int f(int i) { static S s; return s.a + i; }
int main(int c, char **) { return f(c); }
CPP
cat > "$work/new.cpp" <<'CPP'
int main(int c, char **) { int *p = new int[c]; p[0] = c; int r = p[0]; delete[] p; return r; }
CPP
cat > "$work/string.cpp" <<'CPP'
#include <string>
int main(int c, char **) { std::string a(c, 'A'); a += "b"; return a.size(); }
CPP
cat > "$work/throw.cpp" <<'CPP'
int f(int c) { if (c > 1) throw c; return 0; }
int main(int c, char **) { try { return f(c); } catch (int i) { return i; } }
CPP

check() {  # NAME LIMIT [FLAG...]: text + data + bss of NAME.cpp at -O2 is at most LIMIT
    name=$1; limit=$2; shift 2
    if ! "$bin-g++" -O2 "$@" "$work/$name.cpp" ${lib[@]+"${lib[@]}"} -o "$work/$name.elf" 2> "$work/err"; then
        echo "spu-cxx-size: FAIL $name does not link: $(head -2 "$work/err" | tr '\n' ' ')"; bad=1; return
    fi
    size=$("$bin-size" "$work/$name.elf" | awk 'NR==2 {print $4}')
    if [ "$size" -le "$limit" ]; then echo "spu-cxx-size: ok   $name${*:+ $*} $size bytes (limit $limit)"
    else echo "spu-cxx-size: FAIL $name${*:+ $*} $size bytes, limit $limit"; bad=1; fi
}
check static 8192
check new 32768
check throw 40960
# Measured 92670 bytes: the string library is linked in whole files.
check string 98304
# Without the unused functions it is about 24 KB.
check string 32768 -ffunction-sections -fdata-sections -Wl,--gc-sections

if "$bin-nm" "$work/static.elf" | grep -q '__cxa_guard_acquire'; then
    echo "spu-cxx-size: FAIL a local static still calls __cxa_guard_acquire"; bad=1
fi
"$bin-g++" -O2 -fthreadsafe-statics -S "$work/static.cpp" -o "$work/ts.s"
grep -q '__cxa_guard_acquire' "$work/ts.s" ||
    { echo "spu-cxx-size: FAIL -fthreadsafe-statics is ignored"; bad=1; }
[ $bad -eq 0 ] && echo "PASS: spu-cxx-size-test" || { echo "FAIL: spu-cxx-size-test"; exit 1; }
