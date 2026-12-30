#!/usr/bin/env bash
# Test that ps3_add_self says when it ignores a keyword: TITLE, APPID and
# CONTENTID are accepted (so no build breaks) but have no effect there — they
# belong to ps3_add_pkg.  Each one that is set draws exactly one warning that
# says "ignored here" and names ps3_add_pkg; all three together draw one
# warning that names all three; a value CMake treats as false (TITLE "OFF")
# still draws the warning; ps3_add_self(app) and ps3_add_self(app
# OUTPUT_DIRECTORY d) draw none.
set -euo pipefail
export MSBUILDDISABLENODEREUSE=1

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
ps3_self_cmake="${1:-${PS3_SELF_CMAKE_FILE:-$repo_root/cmake/ps3-self.cmake}}"

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

note() {
    printf 'cmake-self-keywords-test: %s\n' "$*"
}

to_cmake_path() {
    if command -v cygpath >/dev/null 2>&1; then
        cygpath -m "$1"
    else
        printf '%s' "$1"
    fi
}

ninja=$(command -v ninja) || fail "Ninja is required; add ninja to PATH"
cmake_ninja="$(to_cmake_path "$ninja")"

if [ -n "${PS3_OUTPUT_TEST_DIR:-}" ]; then
    tmp="$PS3_OUTPUT_TEST_DIR"
    [ ! -e "$tmp" ] || fail "fresh PS3_OUTPUT_TEST_DIR required"
    mkdir -p "$tmp"
else
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
fi

mock_ps3dev="$tmp/mock_ps3dev"
mock_bin="$mock_ps3dev/bin"
mkdir -p "$mock_bin" "$mock_ps3dev/ppu/lib"
touch "$mock_ps3dev/ppu/lib/lv2-prx.specs" \
      "$mock_ps3dev/ppu/lib/lv2-prx.ld" \
      "$mock_ps3dev/ppu/lib/lv2-prx-crt.o"

# The mock tools only have to exist for the configure step; nothing is built.
for tool in sprxlinker make_self fself make_self_npdrm sfo pkg package_finalize \
            prx-gen make_sprx mock_strip; do
    cat << 'EOF' > "$mock_bin/$tool"
#!/bin/sh
exit 0
EOF
done
chmod +x "$mock_bin"/*

cmake_mock_ps3dev="$(to_cmake_path "$mock_ps3dev")"
cmake_mock_strip="$(to_cmake_path "$mock_bin/mock_strip")"
cmake_ps3_self="$(to_cmake_path "$ps3_self_cmake")"

# configure_case <name> <extra ps3_add_self arguments...>
# Configures a project that calls ps3_add_self with the given arguments and
# prints the configure log; the caller checks the warnings in it.
configure_case() {
    local name="$1"; shift
    local src="$tmp/$name-src"
    local bld="$tmp/$name-bld"
    mkdir -p "$src" "$bld"
    cat << 'EOF' > "$src/main.c"
int main(void) { return 0; }
EOF
    cat << EOF > "$src/CMakeLists.txt"
cmake_minimum_required(VERSION 3.20)
project(keywords_test C)

set(_PS3_SELF_SDK_INSTALL_PROBED TRUE CACHE BOOL "" FORCE)
set(_PS3_PRX_SKIP_LINK_FLAGS TRUE CACHE BOOL "" FORCE)
set(CMAKE_STRIP "$cmake_mock_strip" CACHE FILEPATH "" FORCE)

include("$cmake_ps3_self")

add_executable(app main.c)
ps3_add_self(app $*)
EOF
    if ! cmake -G Ninja -S "$src" -B "$bld" \
        -DCMAKE_MAKE_PROGRAM="$cmake_ninja" \
        -DPS3DEV="$cmake_mock_ps3dev" \
        -DPS3DK="$cmake_mock_ps3dev" > "$bld/configure.log" 2>&1; then
        cat "$bld/configure.log" >&2
        fail "cmake configure failed for $name"
    fi
    printf '%s' "$bld/configure.log"
}

# Count the CMake warnings that name TITLE, APPID and CONTENTID for
# ps3_add_self.  A warning line looks like:
#   CMake Warning at ...: <message>
count_ignored_warnings() {
    local log="$1"
    grep -c "ps3_add_self: ignored here" "$log" || true
}
count_keyword_in_ignored() {
    # The keyword name must be found in the warning, also when CMake wraps
    # the long warning over several lines.
    local log="$1" kw="$2"
    grep -A2 "ps3_add_self: ignored here" "$log" | grep -c "$kw" || true
}

# -----------------------------------------------------------------------------
# Case 1: TITLE only — exactly one warning naming TITLE and ps3_add_pkg
# -----------------------------------------------------------------------------
note "case 1: ps3_add_self(app TITLE \"x\") warns once, naming TITLE and ps3_add_pkg"
log=$(configure_case title TITLE "x")
n=$(count_ignored_warnings "$log")
[ "$n" -eq 1 ] || fail "case 1: expected exactly one ignored-here warning, got $n in:
$log"
kw=$(count_keyword_in_ignored "$log" TITLE)
[ "$kw" -ge 1 ] || fail "case 1: the warning does not name TITLE (wrapped or not): $log"
pkg=$(count_keyword_in_ignored "$log" ps3_add_pkg)
[ "$pkg" -ge 1 ] || fail "case 1: the warning does not name ps3_add_pkg (wrapped or not): $log"
note "case 1: ok"

# -----------------------------------------------------------------------------
# Case 2: APPID only — exactly one warning naming APPID and ps3_add_pkg
# -----------------------------------------------------------------------------
note "case 2: ps3_add_self(app APPID \"x\") warns once, naming APPID and ps3_add_pkg"
log=$(configure_case appid APPID "x")
n=$(count_ignored_warnings "$log")
[ "$n" -eq 1 ] || fail "case 2: expected exactly one ignored-here warning, got $n in:
$log"
kw=$(count_keyword_in_ignored "$log" APPID)
[ "$kw" -ge 1 ] || fail "case 2: the warning does not name APPID (wrapped or not): $log"
pkg=$(count_keyword_in_ignored "$log" ps3_add_pkg)
[ "$pkg" -ge 1 ] || fail "case 2: the warning does not name ps3_add_pkg (wrapped or not): $log"
note "case 2: ok"

# -----------------------------------------------------------------------------
# Case 3: CONTENTID only — exactly one warning naming CONTENTID and ps3_add_pkg
# -----------------------------------------------------------------------------
note "case 3: ps3_add_self(app CONTENTID \"x\") warns once, naming CONTENTID and ps3_add_pkg"
log=$(configure_case contentid CONTENTID "x")
n=$(count_ignored_warnings "$log")
[ "$n" -eq 1 ] || fail "case 3: expected exactly one ignored-here warning, got $n in:
$log"
kw=$(count_keyword_in_ignored "$log" CONTENTID)
[ "$kw" -ge 1 ] || fail "case 3: the warning does not name CONTENTID (wrapped or not): $log"
pkg=$(count_keyword_in_ignored "$log" ps3_add_pkg)
[ "$pkg" -ge 1 ] || fail "case 3: the warning does not name ps3_add_pkg (wrapped or not): $log"
note "case 3: ok"

# -----------------------------------------------------------------------------
# Case 4: all three together — one warning naming all three
# -----------------------------------------------------------------------------
note "case 4: all three together give exactly one warning naming all three"
log=$(configure_case allthree TITLE "x" APPID "y" CONTENTID "z")
n=$(count_ignored_warnings "$log")
[ "$n" -eq 1 ] || fail "case 4: expected exactly one ignored-here warning, got $n in:
$log"
for kw in TITLE APPID CONTENTID ps3_add_pkg; do
    found=$(count_keyword_in_ignored "$log" "$kw")
    [ "$found" -ge 1 ] || fail "case 4: the warning does not name $kw (wrapped or not): $log"
done
note "case 4: ok"

# -----------------------------------------------------------------------------
# Case 5: no keyword — no warning
# -----------------------------------------------------------------------------
note "case 5: ps3_add_self(app) gives no warning"
log=$(configure_case plain)
n=$(count_ignored_warnings "$log")
[ "$n" -eq 0 ] || fail "case 5: expected no ignored-here warning, got $n in:
$log"
note "case 5: ok"

# -----------------------------------------------------------------------------
# Case 6: OUTPUT_DIRECTORY only — no warning
# -----------------------------------------------------------------------------
note "case 6: ps3_add_self(app OUTPUT_DIRECTORY d) gives no warning"
log=$(configure_case outdir OUTPUT_DIRECTORY "$tmp/case6-out")
n=$(count_ignored_warnings "$log")
[ "$n" -eq 0 ] || fail "case 6: expected no ignored-here warning, got $n in:
$log"
note "case 6: ok"

# -----------------------------------------------------------------------------
# Case 7: a value CMake treats as false still draws the warning
# -----------------------------------------------------------------------------
note "case 7: ps3_add_self(app TITLE "OFF") gives exactly one warning naming TITLE"
log=$(configure_case title-off TITLE "OFF")
n=$(count_ignored_warnings "$log")
[ "$n" -eq 1 ] || fail "case 7: expected exactly one ignored-here warning, got $n in:
$log"
kw=$(count_keyword_in_ignored "$log" TITLE)
[ "$kw" -ge 1 ] || fail "case 7: the warning does not name TITLE (wrapped or not): $log"
note "case 7: ok"

echo "cmake-self-keywords-test: PASS"
