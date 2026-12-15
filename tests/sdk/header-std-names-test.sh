#!/usr/bin/env bash
# Platform programs include one SDK header and use errno values, memset, printf
# and so on without including the C library header themselves.  Each row of
# header-std-names.txt names an SDK header and the C library headers it brings
# in; the header alone must be enough.  Compiled as C++98 in ILP32 and C++17 in
# LP64.
#
# usage: header-std-names-test.sh [--ps3dev DIR] [--include DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; inc="$root/sdk/include"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) inc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "header-std-names: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
{ [ -x "$cxx" ] || [ -x "$cxx.exe" ]; } || { echo "header-std-names: FAIL: no PPU compiler under $ps3dev"; exit 1; }
rows=0; bad=0
while read -r header needs; do
    case "$header" in ''|'#'*) continue ;; esac
    body=
    for need in $needs; do
        case "$need" in
            errno.h)  body="$body int e() { return EAGAIN + ENOMEM; }" ;;
            string.h) body="$body void s(char *p) { memset(p, 0, 4); }" ;;
            stdlib.h) body="$body void m() { free(malloc(4)); }" ;;
            stdio.h)  body="$body void o() { printf(\"x\"); }" ;;
            time.h)   body="$body time_t t(struct tm *p) { return mktime(p); }" ;;
            sys/utime.h) body="$body int u(const char *p) { struct utimbuf b = { 0, 0 }; return utime(p, &b); }" ;;
            *) echo "header-std-names: FAIL: unknown name $need for $header"; exit 1 ;;
        esac
    done
    for mode in "-std=gnu++98" "-std=gnu++17 -mlp64"; do
        rows=$((rows + 1))
        if ! out=$(printf '#include <%s>\n%s\n' "$header" "$body" |
                   "$cxx" $mode -w -I"$inc" -fsyntax-only -x c++ - 2>&1); then
            echo "header-std-names: FAIL $header ($mode)"
            printf '%s\n' "$out" | grep -m2 error | sed 's/^/    /'
            bad=$((bad + 1))
        fi
    done
done < "$root/tests/sdk/header-std-names.txt"
[ $rows -gt 0 ] || { echo "header-std-names: FAIL: no rows"; exit 1; }
echo "header-std-names: $((rows - bad)) of $rows pass"
[ $bad -eq 0 ] && echo "PASS: header-std-names-test" || { echo "FAIL: header-std-names-test"; exit 1; }
