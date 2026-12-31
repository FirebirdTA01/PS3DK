#!/usr/bin/env bash
# Start the programs of a Linux package on a clean Ubuntu 24.04, as a user has it.
#
# release.yml runs this in a fresh ubuntu:24.04 container, where nothing of the
# build is installed: only the packages below, the ones docs/building.md names.
#   - every x86-64 program and shared library: ldd finds every library and
#     every symbol version (the window tools too; the libraries of the desktop
#     are loaded later and cannot be tested without one);
#   - every program in bin/: starts with --version;
#   - the compilers: compile a line of C, which starts cc1 and as as well.
#
# usage: linux-clean-start.sh [--install] <folder>
#   --install   install the packages first (needs root, meant for a container)
# env:   START_LIMIT   seconds a program may take to start and end (default 60)
# Exit 0 pass, 1 a program does not start, 2 the check could not be done.
set -u
packages=(libasound2t64 libelf1t64 libexpat1 libgmp10 liblzma5 libmpfr6 libncursesw6
          libreadline8t64 libssl3t64 libstdc++6 libtinfo6 libxxhash0 libzstd1 zlib1g)
say() { echo "linux-clean-start: $*"; }
if [ "${1:-}" = --install ]; then
    shift
    { apt-get update -q && DEBIAN_FRONTEND=noninteractive apt-get install -yq --no-install-recommends "${packages[@]}"; } > /tmp/apt.log 2>&1 \
        || { cat /tmp/apt.log; say "ERROR the packages cannot be installed"; exit 2; }
fi
if [ $# != 1 ] || [ ! -d "$1" ]; then say "ERROR no such folder: ${1:-}"; exit 2; fi
root="$(cd "$1" && pwd)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cd "$work" || exit 2
limit="${START_LIMIT:-60}"
status=0 checked=0 started=0 compiled=0
bad() { say "FAIL $*"; status=1; }

while IFS= read -r -d '' f; do
    # ELF, 64 bit, little endian, x86-64; a program or a shared library
    read -r magic kind machine < <(od -An -v -tx1 -N20 "$f" | tr -d ' \n' | sed -E 's/^(.{12}).{20}(.{4})(.{4}).*/\1 \2 \3/')
    if [ "$magic" != 7f454c460201 ] || [ "$machine" != 3e00 ]; then continue; fi
    case "$kind" in 0200|0300) ;; *) continue ;; esac
    checked=$((checked + 1)); name="${f#"$root"/}"
    if ! out="$(ldd "$f" 2>&1)" || grep -q 'not found' <<< "$out"; then
        bad "$name: $(grep 'not found' <<< "$out" | sed 's/^[[:space:]]*//' | sort -u | tr '\n' ';')"
        continue
    fi
    case "$name" in bin/*|*/bin/*) ;; *) continue ;; esac
    how=--version
    case "$name" in */package_finalize) how= ;; esac      # takes --version for a file and dies when there is none; alone it prints its usage
    out="$(timeout -k 5 "$limit" "$f" $how < /dev/null 2>&1)"; rc=$?
    started=$((started + 1))
    # old tools end with 1 or 255 here; 126 and 127: not started, 129 to 192: killed by a signal
    # a tool that waits, for a window for example, must not hold the job
    if [ "$rc" = 124 ] || [ "$rc" = 137 ]; then bad "$name $how did not end within $limit s"; continue; fi
    if [ "$rc" = 126 ] || [ "$rc" = 127 ] || { [ "$rc" -gt 128 ] && [ "$rc" -le 192 ]; }; then bad "$name $how ends with $rc: ${out:0:200}"; fi
    case "$name" in *-gdb|*-gcc|*-ld|*-as)
        if [ "$rc" != 0 ] || [ -z "$out" ]; then bad "$name --version ends with $rc: ${out:0:200}"; fi ;;
    esac
    case "$name" in *-elf-gcc)
        echo 'int f(int a) { return a + 1; }' > t.c; rm -f t.o
        if out="$(timeout -k 5 "$limit" "$f" -O2 -c t.c -o t.o 2>&1)" && [ -s t.o ]; then compiled=$((compiled + 1)); else bad "$name does not compile: ${out:0:300}"; fi ;;
    esac
done < <(find "$root" -type f \( -perm /111 -o -name '*.so' -o -name '*.so.*' \) -print0 | sort -z)
if [ "$checked" = 0 ] || [ "$started" = 0 ]; then say "ERROR no Linux program found in $1"; exit 2; fi
say "$checked programs and libraries checked, $started started, $compiled compilers used, status $status"
exit $status
