#!/usr/bin/env bash
# Test that ps3_add_self says when it ignores a keyword: TITLE, APPID and
# CONTENTID are accepted (so no build breaks) but have no effect there — they
# belong to ps3_add_pkg.  Each one that is set draws exactly one warning that
# names it and ps3_add_pkg; all three together draw one warning that names all
# three; ps3_add_self(app) and ps3_add_self(app OUTPUT_DIRECTORY d) draw none.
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
count_title_warnings() {
    local log="$1"
    grep -c "ps3_add_self: TITLE" "$log" || true
}
count_appid_warnings() {
    local log="$1"
    grep -c "ps3_add_self: APPID" "$log" || true
}
count_contentid_warnings() {
    local log="$1"
    grep -c "ps3_add_self: CONTENTID" "$log" || true
}

# -----------------------------------------------------------------------------
# Case 1: TITLE only — exactly one warning naming TITLE and ps3_add_pkg
# -----------------------------------------------------------------------------
note "case 1: ps3_add_self(app TITLE \"x\") warns once, naming TITLE and ps3_add_pkg"
log=$(configure_case title TITLE "x")
n=$(count_title_warnings "$log")
[ "$n" -eq 1 ] || fail "case 1: expected exactly one TITLE warning, got $n in:
$log"
grep -q "ps3_add_pkg" <<< "$(grep "ps3_add_self: TITLE" "$log" | head -1)" \
    || fail "case 1: the TITLE warning does not name ps3_add_pkg: $(grep "ps3_add_self: TITLE" "$log" | head -1)"
note "case 1: ok"

# -----------------------------------------------------------------------------
# Case 2: APPID only — exactly one warning naming APPID and ps3_add_pkg
# -----------------------------------------------------------------------------
note "case 2: ps3_add_self(app APPID \"x\") warns once, naming APPID and ps3_add_pkg"
log=$(configure_case appid APPID "x")
n=$(count_appid_warnings "$log")
[ "$n" -eq 1 ] || fail "case 2: expected exactly one APPID warning, got $n in:
$log"
grep -q "ps3_add_pkg" <<< "$(grep "ps3_add_self: APPID" "$log" | head -1)" \
    || fail "case 2: the APPID warning does not name ps3_add_pkg: $(grep "ps3_add_self: APPID" "$log" | head -1)"
note "case 2: ok"

# -----------------------------------------------------------------------------
# Case 3: CONTENTID only — exactly one warning naming CONTENTID and ps3_add_pkg
# -----------------------------------------------------------------------------
note "case 3: ps3_add_self(app CONTENTID \"x\") warns once, naming CONTENTID and ps3_add_pkg"
log=$(configure_case contentid CONTENTID "x")
n=$(count_contentid_warnings "$log")
[ "$n" -eq 1 ] || fail "case 3: expected exactly one CONTENTID warning, got $n in:
$log"
grep -q "ps3_add_pkg" <<< "$(grep "ps3_add_self: CONTENTID" "$log" | head -1)" \
    || fail "case 3: the CONTENTID warning does not name ps3_add_pkg: $(grep "ps3_add_self: CONTENTID" "$log" | head -1)"
note "case 3: ok"

# -----------------------------------------------------------------------------
# Case 4: all three together — one warning naming all three
# -----------------------------------------------------------------------------
note "case 4: all three together give one warning naming all three"
log=$(configure_case allthree TITLE "x" APPID "y" CONTENTID "z")
# One warning line that names all three keywords at once.
n=$(grep -c "ps3_add_self:.*TITLE.*APPID.*CONTENTID\|ps3_add_self:.*CONTENTID.*APPID.*TITLE\|ps3_add_self:.*APPID.*TITLE.*CONTENTID" "$log" || true)
[ "$n" -ge 1 ] || fail "case 4: expected one warning naming TITLE, APPID and CONTENTID, got $n in:
$log"
note "case 4: ok"

# -----------------------------------------------------------------------------
# Case 5: no keyword — no warning
# -----------------------------------------------------------------------------
note "case 5: ps3_add_self(app) gives no warning"
log=$(configure_case plain)
n=$(( $(count_title_warnings "$log") + $(count_appid_warnings "$log") + $(count_contentid_warnings "$log") ))
[ "$n" -eq 0 ] || fail "case 5: expected no warning, got $n in:
$log"
note "case 5: ok"

# -----------------------------------------------------------------------------
# Case 6: OUTPUT_DIRECTORY only — no warning
# -----------------------------------------------------------------------------
note "case 6: ps3_add_self(app OUTPUT_DIRECTORY d) gives no warning"
log=$(configure_case outdir OUTPUT_DIRECTORY "$tmp/case6-out")
n=$(( $(count_title_warnings "$log") + $(count_appid_warnings "$log") + $(count_contentid_warnings "$log") ))
[ "$n" -eq 0 ] || fail "case 6: expected no warning, got $n in:
$log"
note "case 6: ok"

echo "cmake-self-keywords-test: PASS"