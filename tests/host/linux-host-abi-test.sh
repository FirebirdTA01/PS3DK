#!/usr/bin/env bash
# scripts/check-linux-host-abi.py, the gate that keeps programs out of the
# Linux packages when Ubuntu 24.04 could not start them.
#
#   1. Small x86-64 programs linked against made libraries, so the result does
#      not depend on the system the test runs on: what 24.04 has -> accepted;
#      a newer glibc, libstdc++ or OpenSSL symbol, libpython, an unknown
#      library, also in a shared library outside bin/ -> refused by name.
#   2. No program at all, no such folder, readelf missing or failing -> error,
#      never a pass.
#   3. release.yml: the three jobs that make Linux programs run on 24.04, keep
#      caches of their own, and run the gate before the upload; the jobs that
#      make Windows programs stay on 26.04.
#
# usage: linux-host-abi-test.sh [--published <folder>]
#   --published: a folder with the Linux tools and the PPU gdb of v0.39.0; the
#   gate must refuse exactly the four programs that did not start on 24.04.
# Exit 0 pass, 1 fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
gate="$root/scripts/check-linux-host-abi.py"
status=0
ok()   { echo "linux-host-abi: ok   $*"; }
fail() { echo "linux-host-abi: FAIL $*"; status=1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

# lib <soname> <version or -> <symbol>: a library that gives one symbol
lib() {
    mkdir -p "$work/lib/$1"
    echo "int $3(void){return 0;}" > "$work/l.c"
    local script=()
    [ "$2" = - ] || { echo "$2 { global: $3; local: *; };" > "$work/l.map"; script=(-Wl,--version-script="$work/l.map"); }
    gcc -shared -fPIC -nostdlib -Wl,-soname,"$1" "${script[@]}" -o "$work/lib/$1/lib.so" "$work/l.c" || exit 1
}
# elf <out> <exe|so> <soname> <version> <symbol>: a program or library that needs it
elf() {
    lib "$3" "$4" "$5"; mkdir -p "$(dirname "$1")"
    echo "int $5(void); void _start(void){$5();}" > "$work/p.c"
    local kind=(-no-pie); [ "$2" = so ] && kind=(-shared)
    gcc "${kind[@]}" -fPIC -nostdlib -o "$1" "$work/p.c" "$work/lib/$3/lib.so" || exit 1
}
# judge <what> <wanted exit> <tree> [text that must be in the output]...
judge() {
    local what="$1" want="$2" tree="$3" out rc t; shift 3
    out="$(python3 -I "$gate" "$tree" 2>&1)"; rc=$?
    [ "$rc" = "$want" ] || { fail "$what: exit $rc, wanted $want"; echo "$out" | sed 's/^/    /'; return; }
    for t in "$@"; do grep -qF -- "$t" <<< "$out" || { fail "$what: no '$t' in the output"; echo "$out" | sed 's/^/    /'; return; }; done
    ok "$what"
}

g="$work/good"; elf "$g/bin/a" exe libm.so.6 GLIBC_2.39 f
elf "$g/bin/b" exe libstdc++.so.6 GLIBCXX_3.4.33 f
elf "$g/bin/c" exe libreadline.so.8 - f
elf "$g/libexec/cc1" exe libstdc++.so.6 CXXABI_1.3.15 f
elf "$g/libexec/liblto_plugin.so" so libc.so.6 GLIBC_2.38 f
echo '#!/bin/sh' > "$g/bin/script"
judge "what 24.04 has is accepted" 0 "$g" "5 programs and libraries checked, 0 refused"

n=0
bad() { # <what> <file in the tree> <exe|so> <soname> <version> <text>
    n=$((n + 1)); local t="$work/bad$n"; elf "$t/bin/good" exe libc.so.6 GLIBC_2.34 f; elf "$t/$2" "$3" "$4" "$5" f
    judge "$1" 1 "$t" "$2" "$6"
}
bad "a glibc symbol that is too new"      bin/x exe libm.so.6 GLIBC_2.43 GLIBC_2.43
bad "GLIBC_2.40, one above the limit"     bin/x exe libc.so.6 GLIBC_2.40 GLIBC_2.40
bad "a libstdc++ symbol that is too new"  bin/x exe libstdc++.so.6 GLIBCXX_3.4.34 GLIBCXX_3.4.34
bad "a C++ ABI that is too new"           bin/x exe libstdc++.so.6 CXXABI_1.3.16 CXXABI_1.3.16
bad "an OpenSSL symbol that is too new"   bin/x exe libcrypto.so.3 OPENSSL_3.2.0 OPENSSL_3.2.0
bad "a kind of version nobody has listed" bin/x exe libc.so.6 GLIBC_ABI_NEW GLIBC_ABI_NEW
bad "libpython"                           bin/x exe libpython3.14.so.1.0 - libpython3.14.so.1.0
bad "a library 24.04 does not have"       bin/x exe libreadline.so.9 - libreadline.so.9
bad "a library outside bin/"              libexec/gcc/p.so so libc.so.6 GLIBC_2.42 GLIBC_2.42

mkdir -p "$work/none/bin"; echo x > "$work/none/bin/readme"
judge "a tree without a program is an error" 2 "$work/none" "no Linux program"
judge "a folder that does not exist is an error" 2 "$work/nowhere" "nowhere"
printf '#!/bin/sh\nexit 1\n' > "$work/readelf-fails"; printf '#!/bin/sh\nexit 0\n' > "$work/readelf-empty"; chmod +x "$work"/readelf-*
READELF="$work/not-there"     judge "readelf missing is an error" 2 "$g" readelf
READELF="$work/readelf-fails" judge "readelf failing is an error" 2 "$g" readelf
READELF="$work/readelf-empty" judge "readelf saying nothing is an error" 2 "$g" readelf
head -c 100 "$g/bin/a" > "$work/cut"; mkdir -p "$work/cuttree/bin"; mv "$work/cut" "$work/cuttree/bin/a"
judge "a program cut short is an error" 2 "$work/cuttree" bin/a

# 2b. scripts/linux-clean-start.sh, the start in a clean container (here without --install)
start="$root/scripts/linux-clean-start.sh"
run_start() { # <what> <wanted exit> <tree> <text>
    out="$(bash "$start" "$3" 2>&1)"; rc=$?
    if [ "$rc" = "$2" ] && grep -qF -- "$4" <<< "$out"; then ok "$1"; else fail "$1: exit $rc, wanted $2 and '$4'"; echo "$out" | sed 's/^/    /'; fi
}
s1="$work/start"; mkdir -p "$s1/bin"; echo 'int main(void){return 0;}' > "$work/m.c"; gcc -o "$s1/bin/tool" "$work/m.c" || exit 1
run_start "a program that starts is accepted" 0 "$s1" "1 programs and libraries checked, 1 started"
s2="$work/start2"; cp -r "$s1" "$s2"; elf "$s2/bin/lost" exe libnothere.so.1 - f
run_start "a program whose library is missing is refused" 1 "$s2" "bin/lost: libnothere.so.1 => not found"
s3="$work/start3"; cp -r "$s1" "$s3"; echo 'int main(void){__builtin_trap();}' > "$work/m.c"; gcc -o "$s3/bin/dies" "$work/m.c" || exit 1
run_start "a program that dies at the start is refused" 1 "$s3" "bin/dies --version ends with"
s5="$work/start5"; cp -r "$s1" "$s5"; echo 'int pause(void); int main(void){for(;;)pause();}' > "$work/m.c"; gcc -o "$s5/bin/waits" "$work/m.c" || exit 1
START_LIMIT=1 run_start "a program that does not end is refused" 1 "$s5" "bin/waits --version did not end within 1 s"
s4="$work/start4"; mkdir -p "$s4/bin"; echo 'int main(void){return 1;}' > "$work/m.c"; gcc -o "$s4/bin/x-elf-gcc" "$work/m.c" || exit 1
run_start "a compiler that does not compile is refused" 1 "$s4" "bin/x-elf-gcc does not compile"
run_start "a tree without a program cannot be checked" 2 "$work/none" "no Linux program"
lost=""; for p in $(sed -n '/^packages=(/,/)/p' "$start" | tr -d '()' | sed 's/packages=//'); do grep -qwF -- "$p" "$root/docs/building.md" || lost="$lost $p"; done
[ -z "$lost" ] && ok "docs/building.md names the packages the container installs" || fail "docs/building.md lacks$lost"

# 3. the workflow
if out="$(python3 -I - "$root/.github/workflows/release.yml" <<'PY'
import re, sys
jobs, name = {}, None
for line in open(sys.argv[1], encoding="utf-8"):
    m = re.match(r"^  ([A-Za-z0-9_-]+):\s*$", line)
    if m:
        name = m.group(1); jobs[name] = []
    elif name:
        jobs[name].append(line.rstrip("\n"))
bad = []
for job in ("build-host-tools-linux", "build-native-ppu", "build-native-spu"):
    body = [l for l in jobs.get(job, []) if not l.lstrip().startswith("#")]
    text = "\n".join(body)
    if "    runs-on: ubuntu-24.04" not in body:
        bad.append(f"{job} does not run on ubuntu-24.04")
    # a cache of finished programs or objects must not come from another system
    for m in re.finditer(r"(?:key: |^\s+)((?:cargo-release|ccache)-\S*)", text, re.M):
        if "ubuntu-24.04" not in m.group(1):
            bad.append(f"{job}: the cache name {m.group(1)} does not name the system")
    gate = [i for i, l in enumerate(body) if "check-linux-host-abi.py" in l]
    up = [i for i, l in enumerate(body) if "actions/upload-artifact@" in l]
    if not gate or not up or min(gate) > min(up):
        bad.append(f"{job} does not run check-linux-host-abi.py before the upload")
    clean = [i for i, l in enumerate(body) if "linux-clean-start.sh --install" in l]
    if not clean or not up or min(clean) > min(up) or "ubuntu:24.04" not in text:
        bad.append(f"{job} does not start its programs on a clean ubuntu:24.04 before the upload")
for job in ("build-host-tools-windows", "build-toolchain-windows"):
    if "    runs-on: ubuntu-26.04" not in jobs.get(job, []):
        bad.append(f"{job} does not run on ubuntu-26.04")
print("\n".join(bad)); sys.exit(bool(bad))
PY
)"; then ok "release.yml: systems, caches and the gate before the upload"; else fail "release.yml:"; echo "$out" | sed 's/^/    /'; fi

if [ "${1:-}" = --published ]; then
    out="$(python3 -I "$gate" "${2:?folder}" 2>&1)"; rc=$?
    got="$(sed -n 's/^REFUSED \([^:]*\):.*/\1/p' <<< "$out" | xargs -r -n1 basename | sort -u | tr '\n' ' ')"
    if [ "$rc" = 1 ] && [ "$got" = "powerpc64-ps3-elf-gdb ps3dk-prof-viewer sfo-gui xmb-media " ]; then ok "v0.39.0: refused exactly $got"
    else fail "v0.39.0: exit $rc, refused '$got'"; fi
    sed 's/^/    /' <<< "$out"
fi
exit $status
