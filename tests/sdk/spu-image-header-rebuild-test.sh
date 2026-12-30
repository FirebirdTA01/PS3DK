#!/usr/bin/env bash
# spu-image-header-rebuild-test.sh - ps3_add_spu_image (cmake/ps3-self.cmake)
# builds an SPU program again when a header changes that one of its sources
# includes, directly or not, and only the objects that include it.  Folders
# with spaces, at the top and in a subdirectory, with Ninja and Makefiles.
#
# With PS3DEV and PS3DK set the real SDK builds the programs.  Without them the
# compiler of this computer stands in for spu-elf-gcc, so that the test never
# skips: what is tested are the rules, not the code.
#
# Optional $1: the ps3-self.cmake to test (default: this tree's).
# GENERATORS: a list with ";" (default: Ninja and Unix Makefiles, as installed).
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
exe=""; [[ ${OS:-} != Windows_NT ]] || exe=.exe
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
native() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s' "$1"; fi; }
helper=$(native "${1:-$root/cmake/ps3-self.cmake}")
[[ -f "$helper" ]] || fail "no helper: $helper"
command -v cmake >/dev/null 2>&1 || fail "no cmake"
cmake_version=$(cmake --version | sed -n '1s/.* //p' | tr -d '\r'); cmake_major=${cmake_version%%.*}
[[ $cmake_major =~ ^[0-9]+$ ]] || fail "cmake version: '$cmake_version'"
if [[ -z ${GENERATORS:-} ]]; then
    ! command -v ninja >/dev/null 2>&1 || GENERATORS=Ninja
    [[ -n $exe ]] || ! command -v make >/dev/null 2>&1 || GENERATORS="${GENERATORS:+$GENERATORS;}Unix Makefiles"
fi
[[ -n ${GENERATORS:-} ]] || fail "neither ninja nor make"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
# The long spelling (-l knows folders that exist): under a short one like
# LONGNA~1 CMake and NMake do not agree on the name of an object, and a changed
# header goes unnoticed.  The helper warns of it, see warns.
if [[ -n $exe ]]; then work=$(cygpath -ml "$work"); fi

if [[ -n ${PS3DEV:-} && -n ${PS3DK:-} ]]; then
    tools="the SDK in $PS3DK"
    sdk=("-DCMAKE_TOOLCHAIN_FILE=$(native "$root/cmake/ps3-ppu-toolchain.cmake")")
else
    cc=$(command -v "${CC:-cc}") || fail "no host C compiler"
    command -v "${CXX:-c++}" >/dev/null 2>&1 || fail "no host C++ compiler"
    tools="stand-ins around $cc"
    d="$work/an sdk"; mkdir -p "$d/bin" "$d/spu/bin" "$d/spu/lib" "$d/spu/include"
    for t in sprxlinker make_self make_self_npdrm fself spu-elf-to-ppu-obj; do printf '#!/bin/sh\nexit 0\n' > "$d/bin/$t"; done
    printf '#!/bin/sh\nexec "%s" "$@"\n' "$cc" > "$d/spu/bin/spu-elf-gcc"
    printf '#!/bin/sh\necho ".section .rodata"; echo ".globl img_bin"; echo "img_bin:"; echo ".incbin \\"$3\\""\necho ".section .note.GNU-stack,\\"\\",%%progbits"\n' > "$d/bin/bin2s"
    chmod +x "$d"/bin/* "$d/spu/bin/spu-elf-gcc"
    sdk=("-DPS3DEV=$d" "-DPS3DK=$d")
fi

marker() { printf '#define %s "%s"\n' "$2" "$3" > "$1"; }     # FILE NAME TEXT
sources() {  # DIR: one SPU program of six sources
    mkdir -p "$1/s pu" "$1/in c/deep"
    printf '#include "colors.h"\n' > "$1/one.fcg"
    touch "$1/two.fcg"
    # Only --help runs during configure. The old compiler is cmake itself.
    if [[ -n $exe ]]; then
        printf '@echo usage: compiler --depfile file\r\n' > "$1/compiler.cmd"
    else
        printf '#!/bin/sh\necho "usage: compiler --depfile file"\n' > "$1/compiler.cmd"
        chmod +x "$1/compiler.cmd"
    fi
    printf 'extern const unsigned char img_bin[];\nint main(void) { return img_bin[0]; }\n' > "$1/main.c"
    printf '#include "outer.h"\nvolatile const char c_text[] = OUTER INNER;\nint main(void) { return c_text[0]; }\n' > "$1/s pu/prog.c"
    printf '#include "deep/inner.h"\n#include "marker.h"\n' > "$1/in c/outer.h"
    marker "$1/in c/marker.h" OUTER outer-1.
    marker "$1/in c/deep/inner.h" INNER inner-1.
    printf '#include "plus.h"\nextern "C" { __attribute__((used)) extern volatile const char cpp_text[] = PLUS; }\n' > "$1/s pu/plus.cpp"
    marker "$1/in c/plus.h" PLUS plus-1.
    printf '#include "asm.h"\n.data\n.globl asm_text\nasm_text:\n.ascii ASM\n#ifdef __ELF__\n#ifdef __linux__\n.section .note.GNU-stack,"",%%progbits\n#endif\n#endif\n' > "$1/s pu/code.S"
    marker "$1/in c/asm.h" ASM asm-1.
    # None of these includes anything.  A .s or .i is not preprocessed.
    printf 'int alone(void) { return 1; }\n' > "$1/s pu/alone.c"
    printf 'int ready(void) { return 2; }\n' > "$1/s pu/ready.i"
    printf '.data\n.globl plain\nplain:\n.byte 1\n' > "$1/s pu/plain.s"
}
rules() {  # TARGET: what a CMakeLists.txt says about the program
    sed "s/TARGET/$1/" <<'CM'
add_executable(TARGET main.c)
# Configure only. Stand in for both tools even on a host without the SDK.
if(WARN_HELPERS)
    set(PS3_TOOL_rsxcgc "${CMAKE_CURRENT_SOURCE_DIR}/compiler.cmd")
    if(WARN_HELPERS STREQUAL "old")
        set(PS3_TOOL_rsxcgc "${CMAKE_COMMAND}")
    endif()
    set(PS3_TOOL_cgcomp "${CMAKE_COMMAND}")
    if(WARN_HELPERS MATCHES "^(rsxcgc|old|all)$")
        ps3_add_cg_shader_rsxcgc(TARGET one.fcg)
    endif()
    if(WARN_HELPERS MATCHES "^(cgcomp|all)$")
        ps3_add_cg_shader(TARGET two.fcg)
    endif()
    if(NOT WARN_HELPERS STREQUAL "all")
        return()
    endif()
endif()
ps3_add_spu_image(TARGET NAME img
    SOURCES "s pu/prog.c" "s pu/plus.cpp" "s pu/code.S" "s pu/alone.c" "s pu/plain.s" "s pu/ready.i"
    CFLAGS "-I${CMAKE_CURRENT_SOURCE_DIR}/in c"
    LDFLAGS -Wl,--undefined=asm_text -Wl,--undefined=cpp_text)
CM
}
project() {  # DIR MINIMUM: the program at the top and again in a subdirectory
    sources "$1"; sources "$1/sub dir"
    { printf 'cmake_minimum_required(VERSION %s)\nproject(headers C CXX ASM)\n' "$2"
      printf 'set(_PS3_SELF_SDK_INSTALL_PROBED TRUE)\nset(_PS3_PRX_SKIP_LINK_FLAGS TRUE)\n'
      printf 'include("%s")\n' "$helper"; rules app; printf 'add_subdirectory("sub dir")\n'; } > "$1/CMakeLists.txt"
    rules app_sub > "$1/sub dir/CMakeLists.txt"
}
build() {  # PROJECT
    cmake --build "$(native "$1/b ld")" > "$1/build.log" 2>&1 || { tail -20 "$1/build.log" >&2; fail "$name: build"; }
}
state() {  # BUILD-DIR/spu/img: name and time of every object and the image
    (cd "$1" && stat -c '%n %y' ./*.o img.bin)
}
changed() { diff "$work/before" "$work/after" | sed -n 's/^> \.\/\([^ ]*\) .*/\1/p; s/^> \(img.bin\) .*/\1/p' | LC_ALL=C sort | paste -sd' ' -; }
image_and() { printf '%s\n' img.bin "$1" | LC_ALL=C sort | paste -sd' ' -; }

still() {  # WHAT: a build now makes nothing of this program again
    state "$img" > "$work/before"; build "$p"; state "$img" > "$work/after"
    [[ -z $(changed) ]] || fail "$1: these were made again: $(changed)"
}
one() {  # NAME SUBDIR: every kind of source in one of the two programs
    local at="$p" bin="$p/b ld" other="$p/b ld/sub dir/spu/img" file macro text object
    if [[ -n $2 ]]; then at="$p/$2"; bin="$p/b ld/$2"; other="$p/b ld/spu/img"; fi
    local img="$bin/spu/img"
    while IFS='|' read -r file macro text object; do
        state "$img" > "$work/before"; state "$other" > "$work/other"
        marker "$at/in c/$file" "$macro" "$text"
        build "$p"
        state "$img" > "$work/after"
        [[ $(changed) == "$(image_and "$object")" ]] || fail "$1: after a change of $file these were made again: '$(changed)', not '$(image_and "$object")'"
        grep -aq "$text" "$img/img.bin" || fail "$1: the SPU program has not the new $file"
        grep -aq "$text" "$bin/app"* || fail "$1: the PPU program has not the new $file"
        state "$other" | cmp -s - "$work/other" || fail "$1: a change of $file reached the other program"
    done <<'LIST'
marker.h|OUTER|outer-2.|prog.c.o
deep/inner.h|INNER|inner-2.|prog.c.o
plus.h|PLUS|plus-2.|plus.cpp.o
asm.h|ASM|asm-2.|code.S.o
LIST
    # Nothing changed: nothing is made again, not even the sources without a depfile.
    still "$1, no change"
    # A header that goes away together with its #include does not stop the build.
    rm "$at/in c/deep/inner.h"
    printf '#include "marker.h"\n#define INNER "gone-3."\n' > "$at/in c/outer.h"
    build "$p"; state "$img" > "$work/after"
    [[ $(changed) == "$(image_and prog.c.o)" ]] || fail "$1: after a header went away: '$(changed)'"
    grep -aq "gone-3." "$img/img.bin" || fail "$1: the program still has the header that went away"
    # Before 4.0 CMake adds the new list of a Makefile project to the old one,
    # so the deleted header stays in it until the next configure.  Then only
    # the source that included it may be built again, and the program is right.
    if [[ $generator == *Makefiles* && $cmake_major -lt 4 ]]; then
        echo "left out: $1, no change after a header went away (CMake $cmake_version is older than 4.0)"
        state "$img" > "$work/before"; build "$p"; state "$img" > "$work/after"
        [[ -z $(changed) || $(changed) == "$(image_and prog.c.o)" ]] || fail "$1: after a header went away these were made again: $(changed)"
        grep -aq "gone-3." "$img/img.bin" || fail "$1: the program is an old one"
        state "$other" | cmp -s - "$work/other" || fail "$1: a header that went away reached the other program"
        cmake "$(native "$p/b ld")" > "$p/configure.log" 2>&1 || fail "$1: second configure"
        build "$p"
    fi
    still "$1, after a header went away"
    echo "ok   $1"
}

warns() {  # NUMBER BUILD-FOLDER [HELPERS]: how many warnings a configure there gives
    cmake -G "$generator" -S "$(native "$p")" -B "$(native "$p/$2/b ld")" "${sdk[@]}" \
        "-DWARN_HELPERS=${3:-}" > "$p/warn.log" 2>&1 \
        || { tail -20 "$p/warn.log" >&2; fail "$generator: configure in $2"; }
    local n; n=$(grep -c '^CMake Warning' "$p/warn.log" || true)
    [[ $n -eq $1 ]] || { cat "$p/warn.log" >&2; fail "$generator: $n warnings in the build folder $2, not $1"; }
    local reason='may not be built again when a header changes. Give the folder by its long path, or use Ninja'
    if [[ ${3:-} == old ]]; then reason='Changed includes will not trigger a rebuild'; fi
    [[ $1 -eq 0 ]] || tr -s ' \r\n' ' ' < "$p/warn.log" | grep -Fq "$reason" \
        || { cat "$p/warn.log" >&2; fail "$generator: the warning does not say what happens and what helps"; }
    echo "ok   $generator, build folder $2: $n warnings"
}

echo "with $tools, CMake $cmake_version"
rows=0
while IFS= read -r -d ';' generator; do
    # 3.16: a project that does not know the policy for depfiles (CMP0116).
    for minimum in 3.20 3.16; do
        name="$generator, minimum $minimum"; p="$work/$rows a project"
        project "$p" "$minimum"
        cmake -Werror=dev -G "$generator" -S "$(native "$p")" -B "$(native "$p/b ld")" "${sdk[@]}" > "$p/configure.log" 2>&1 \
            || { tail -20 "$p/configure.log" >&2; fail "$name: configure"; }
        ! grep -i 'warning' "$p/configure.log" || fail "$name: configure warns"
        build "$p"
        one "$name, top" ""
        one "$name, subdirectory" "sub dir"
        rows=$((rows + 2))
    done
    # Two programs, one warning, and only where it is true.
    n=0
    if [[ $generator == "NMake Makefiles" ]]; then
        n=1
        warns 1 'LONGNA~1.DIR'; warns 0 'x~1y'
    fi
    warns "$n" 'LONGNA~1'
    warns "$n" 'RSXCGC~1' rsxcgc
    warns 0 'CGCOMP~1' cgcomp
    warns 1 'OLD~1' old
    warns "$n" 'MIXED~1' all
    warns 0 'normal' all
    warns 0 'Müller' all
done <<< "$GENERATORS;"
[[ $rows -gt 0 ]] || fail "nothing was tested"
echo "spu-image-header-rebuild-test: PASS ($rows programs)"
