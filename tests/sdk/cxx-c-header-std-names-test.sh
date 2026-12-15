#!/usr/bin/env bash
# <stdio.h> and the other C headers also declare their names in namespace std
# (PPU GCC patch 0098, SPU GCC patch 0050), in any include order.
#
# usage: cxx-c-header-std-names-test.sh [--ps3dev DIR] [--include DIR]
#   --include  a directory that is searched first (to try the headers without
#              a new compiler)
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"; inc=()
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) inc=(-I"$2"); shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "cxx-c-header-std-names: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
rows=0; bad=0

row() {  # NAME: compile $work/t.cpp for PPU and SPU in each C++ version
    for cc in ppu/bin/powerpc64-ps3-elf-g++ spu/bin/spu-elf-g++; do
        for std in gnu++98 c++98 gnu++11 gnu++17 gnu++23; do
            rows=$((rows + 1))
            "$ps3dev/$cc" -std=$std -Wall -Wextra -Werror ${inc[@]+"${inc[@]}"} \
                -c "$work/t.cpp" -o "$work/t.o" > "$work/err" 2>&1 && continue
            echo "cxx-c-header-std-names: FAIL $1 ${cc%%/*} $std: $(grep -m1 error "$work/err" | sed 's/.*error: //')"
            bad=$((bad + 1))
        done
    done
}
one() {  # HEADER BODY
    printf '#include <%s.h>\nint f() { %s }\n' "$1" "$2" > "$work/t.cpp"
    row "<$1.h>"
}
one stdio    'std::FILE *p = 0; return std::printf("x") + (p == 0);'
one string   'char a[4]; std::memcpy(a, "abc", 4); return (int)std::strlen(a);'
one ctype    'return std::isalpha(65);'
one time     'return (int)std::time(0);'
one wchar    'return (int)std::wcslen(L"a");'
one wctype   'return std::iswalpha(65);'
one setjmp   'std::jmp_buf b; return sizeof b;'
one locale   'return std::localeconv() != 0;'
one stddef   'std::size_t n = 1; std::ptrdiff_t d = 1; return (int)(n + d);'
one stdint   'std::uint32_t v = 1; return (int)v;'
one inttypes 'std::uint32_t v = 1; std::imaxdiv_t d = std::imaxdiv(7, 2); return (int)(v + d.quot + std::imaxabs(-1) + std::strtoimax("1", 0, 10) + std::strtoumax("1", 0, 10) + std::wcstoimax(L"1", 0, 10) + std::wcstoumax(L"1", 0, 10));'

# <stddef.h> does not bring std::byte into programs with a byte of their own.
printf '#include <stddef.h>\n#include <stdio.h>\n#include <string.h>\nusing namespace std;\ntypedef unsigned char byte;\nbyte g;\n' > "$work/t.cpp"
row "own byte type"

# A program's own min and max macros outlive the C headers, and macros defined
# after a C header do not reach the C++ headers that follow.
macros=$'#define min(a, b) ((a) < (b) ? (a) : (b))\n#define max(a, b) ((a) > (b) ? (a) : (b))\n'
for h in stdio string ctype time wchar wctype setjmp locale stddef stdint inttypes; do
    printf '%s#include <%s.h>\nint f(int x) { return min(max(x, 1), 2); }\n' "$macros" "$h" > "$work/t.cpp"
    row "min and max kept by <$h.h>"
    printf '#include <%s.h>\n%s#include <vector>\n#include <algorithm>\nint f() { return std::min(1, 2); }\n' "$h" "$macros" > "$work/t.cpp"
    row "macros between <$h.h> and C++ headers"
done

# Every header in both orders, before and after C++ headers.
fwd="stddef string stdio stdint time wchar wctype ctype setjmp locale inttypes stdlib math"
rev="math stdlib inttypes locale setjmp ctype wctype wchar time stdint stdio string stddef"
for order in "$fwd" "$rev"; do
    c=""; for h in $order; do c="$c#include <$h.h>"$'\n'; done
    x=$'#include <string>\n#include <vector>\n#include <algorithm>\n#include <iostream>\n'
    use='int f() { std::string s("a"); return (int)std::strlen(s.c_str()) + std::isalpha(65); }'
    printf '%s%s%s\n' "$c" "$x" "$use" > "$work/t.cpp"; row "C headers first (${order%% *} first)"
    printf '%s%s%s\n' "$x" "$c" "$use" > "$work/t.cpp"; row "C++ headers first (${order%% *} first)"
done
# The compiler build compiles C sources with the C++ include directory on the
# path, so every header there must also be valid C.
for cc in ppu/bin/powerpc64-ps3-elf spu/bin/spu-elf; do
    triple=${cc##*/}
    for dir in "$ps3dev/${cc%%/*}/$triple"/include/c++/*/; do
        for order in "$fwd" "$rev"; do
            for h in $order; do printf '#include <%s.h>\n' "$h"; done > "$work/t.c"
            printf 'size_t f(const char *s) { return strlen(s) + (size_t)isalpha(65); }\n' >> "$work/t.c"
            rows=$((rows + 1))
            "$ps3dev/$cc-gcc" -std=gnu11 ${inc[@]+"${inc[@]}"} -I"$dir" -I"$dir$triple" \
                -c "$work/t.c" -o "$work/t.o" > "$work/err" 2>&1 && continue
            echo "cxx-c-header-std-names: FAIL C source ${cc%%/*} (${order%% *} first): $(grep -m1 error "$work/err" | sed 's/.*error: //')"
            bad=$((bad + 1))
        done
    done
done
echo "cxx-c-header-std-names: $rows compiles, $bad failed"
[ $bad -eq 0 ] && echo "PASS: cxx-c-header-std-names-test" || { echo "FAIL: cxx-c-header-std-names-test"; exit 1; }
