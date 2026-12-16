#!/usr/bin/env bash
# Two programs of one folder, each embedding a same-named SPU image.
#
# The fix: a folder-scope counter gives the first image of a NAME the bare path
# and each later one its own __N folder, so no two custom commands share an
# OUTPUT.  The test builds three programs with the same NAME, asserts all three
# images land in different directories and differ in content, and checks that the
# first image keeps the bare path.
#
# SKIPS when the cross toolchain is absent (host toolchain-less CI).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
ps3_self_cmake="${1:-$repo_root/cmake/ps3-self.cmake}"

skip() { printf 'spu-image-same-name: SKIP (%s)\n' "$*"; exit 0; }
[ -n "${PS3DEV:-}" ] && [ -n "${PS3DK:-}" ] || skip "set PS3DEV and PS3DK to an installed SDK"
[ -x "$PS3DEV/spu/bin/spu-elf-gcc" ] || skip "PS3DEV spu toolchain not found"
command -v cmake >/dev/null 2>&1 || skip "cmake not found"
[ -f "$ps3_self_cmake" ] || skip "ps3-self.cmake not found: $ps3_self_cmake"

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
note() { printf 'spu-image-same-name: %s\n' "$*"; }

work="$(mktemp -d "${TMPDIR:-/tmp}/spu-image-same-name.XXXXXX")"
[ -n "${KEEP_TMP:-}" ] || trap 'rm -rf "$work"' EXIT

mkdir -p "$work/src" "$work/src/folder1" "$work/src/folder2"
cat > "$work/src/CMakeLists.txt" << EOF
cmake_minimum_required(VERSION 3.20)
project(same_name C CXX ASM)
set(_PS3_SELF_SDK_INSTALL_PROBED TRUE CACHE BOOL "" FORCE)
include("$ps3_self_cmake")
add_executable(app1 "\${CMAKE_CURRENT_SOURCE_DIR}/main.c")
add_executable(app2 "\${CMAKE_CURRENT_SOURCE_DIR}/main.c")
add_executable(app3 "\${CMAKE_CURRENT_SOURCE_DIR}/main.c")
ps3_add_spu_image(app1 NAME img SOURCES "\${CMAKE_CURRENT_SOURCE_DIR}/spu1.c")
ps3_add_spu_image(app2 NAME img SOURCES "\${CMAKE_CURRENT_SOURCE_DIR}/spu2.c")
ps3_add_spu_image(app3 NAME img SOURCES "\${CMAKE_CURRENT_SOURCE_DIR}/spu3.c")
ps3_bin2s(app1 "\${CMAKE_CURRENT_SOURCE_DIR}/folder1/same.txt")
ps3_bin2s(app2 "\${CMAKE_CURRENT_SOURCE_DIR}/folder2/same.txt")
EOF
printf 'int main(void) { return 0; }\n' > "$work/src/main.c"
printf 'int main(void) { return 42; }\n' > "$work/src/spu1.c"
printf 'int main(void) { return 43; }\n' > "$work/src/spu2.c"
printf 'int main(void) { return 44; }\n' > "$work/src/spu3.c"
printf 'AAA\n' > "$work/src/folder1/same.txt"
printf 'BBB\n' > "$work/src/folder2/same.txt"

toolchain="$repo_root/cmake/ps3-ppu-toolchain.cmake"

for gen in Ninja "Unix Makefiles"; do
    note "generator: $gen"
    bld="$work/build-${gen// /_}"
    rm -rf "$bld"
    cmake -S "$work/src" -B "$bld" -G "$gen" \
        -DCMAKE_TOOLCHAIN_FILE="$toolchain" > "$bld.configure.log" 2>&1 || {
        tail -n 15 "$bld.configure.log" >&2
        fail "$gen: configure failed"
    }
    cmake --build "$bld" > "$bld.build.log" 2>&1 || {
        tail -n 15 "$bld.build.log" >&2
        fail "$gen: build failed"
    }

    img1="$bld/spu/img/img.bin"
    img2="$bld/spu/img__1/img.bin"
    img3="$bld/spu/img__2/img.bin"
    [ -f "$img1" ] || fail "$gen: first image not at the bare path"
    [ -f "$img2" ] || fail "$gen: second image not at __1"
    [ -f "$img3" ] || fail "$gen: third image not at __2"
    cmp -s "$img1" "$img2" && fail "$gen: first and second images are identical"
    cmp -s "$img1" "$img3" && fail "$gen: first and third images are identical"
    cmp -s "$img2" "$img3" && fail "$gen: second and third images are identical"
    note "  $gen: three images in different directories, all differ"

    s1="$bld/same.txt.s"
    s2="$bld/same.txt__1/same.txt.s"
    [ -f "$s1" ] || fail "$gen: first bin2s .s not at the bare path"
    [ -f "$s2" ] || fail "$gen: second bin2s .s not at __1"
    cmp -s "$s1" "$s2" && fail "$gen: the two bin2s .s files are identical"
    note "  $gen: two bin2s .s files in different directories, differ"
done

note "PASS"
