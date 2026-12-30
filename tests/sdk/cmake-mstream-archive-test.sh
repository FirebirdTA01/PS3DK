#!/usr/bin/env bash
# cmake-mstream-archive-test.sh - the samples with both initializers of libmstream link the archive
# that fits MSTREAM_SPURS, also when it changes in a build folder that exists, and an archive that
# somebody names.  Read from the generated link command; nothing is compiled for the PS3, and
# stand-ins take the place of cmake/ps3-self.cmake.  Then mutants of samples/audio/common/mstream.cmake.
#
# SAMPLES names another copy of samples/audio.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
SAMPLES=${SAMPLES:-$root/samples/audio}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v cmake > /dev/null 2>&1 || fail "no cmake"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
names=(hello-mstream-1 hello-mstream-2 hello-mstream-vag)
# No other sample may choose by itself.
for f in "$SAMPLES"/*/CMakeLists.txt; do
    s=$(basename "$(dirname "$f")")
    if grep -q MSTREAM_SPURS "$f" && [[ " ${names[*]} " != *" $s "* ]]; then fail "$s has MSTREAM_SPURS and is not in this test"; fi
done

mkdir "$work/modules"
cat > "$work/modules/ps3-self.cmake" <<'CMAKE'
function(ps3_add_self target)
    set_property(TARGET ${target} PROPERTY PS3_SELF_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endfunction()
function(ps3_add_spu_image)
endfunction()
function(ps3_add_vag project)
    cmake_parse_arguments(V "" "OUT_DIR;OUTPUT_VARIABLE" "" ${ARGN})
    get_filename_component(name "${project}" NAME_WE)
    add_custom_command(OUTPUT "${V_OUT_DIR}/${name}.vag" COMMAND "${CMAKE_COMMAND}" -E touch "${V_OUT_DIR}/${name}.vag")
    set(${V_OUTPUT_VARIABLE} "${V_OUT_DIR}/${name}.vag" PARENT_SCOPE)
endfunction()
function(ps3_add_pkg target)
    set(pkg "${CMAKE_CURRENT_BINARY_DIR}/${target}.pkg")
    add_custom_command(OUTPUT "${pkg}" COMMAND "${CMAKE_COMMAND}" -E touch "${pkg}")
    add_custom_target(${target}_pkg DEPENDS "${pkg}")
endfunction()
CMAKE

# expect SAMPLES SAMPLE FOLDER ARCHIVE ARGUMENTS...: configures, and looks at the link command
expect() {
    local samples=$1 sample=$2 dir=$3 want=$4 line; shift 4
    cmake -G "Unix Makefiles" -S "$samples/$sample" -B "$dir" "-DCMAKE_MODULE_PATH=$work/modules" "$@" > "$dir.log" 2>&1 \
        || { echo "$sample $*: configure failed: $(grep -A3 'CMake Error' "$dir.log" | head -c 300)"; return 1; }
    line=$(cat "$dir/CMakeFiles/$sample.dir/link.txt")
    [[ " $line " == *" $want "* && $(grep -oE '(^| )[^ ]*mstream(Thread|SPURS)AT3[^ ]*|[^ ]*my-archive[^ ]*' <<< "$line" | wc -l) -eq 1 ]] \
        || { echo "$sample $*: does not link $want: $line"; return 1; }
    # the program is compiled for the same initializer
    if [[ " $* " == *" -DMSTREAM_SPURS=ON "* ]]; then grep -q MSTREAM_SPURS "$dir/CMakeFiles/$sample.dir/flags.make"
    else ! grep -q MSTREAM_SPURS "$dir/CMakeFiles/$sample.dir/flags.make"; fi || { echo "$sample $*: compiled for the other initializer"; return 1; }
}
count=0
cases() {  # SAMPLES FOLDER
    local all=$1 to=$2 s
    mkdir -p "$to"
    for s in "${names[@]}"; do
        # one folder, changed twice, and back without the option
        expect "$all" $s "$to/$s-a" -lmstreamThreadAT3 || return 1
        expect "$all" $s "$to/$s-a" -lmstreamSPURSAT3 -DMSTREAM_SPURS=ON || return 1
        expect "$all" $s "$to/$s-a" -lmstreamThreadAT3 -DMSTREAM_SPURS=OFF || return 1
        # a folder from before: the name of that time is in its cache
        expect "$all" $s "$to/$s-b" -lmstreamThreadAT3 -DMSTREAM_ARCHIVE=mstreamThreadAT3 || return 1
        expect "$all" $s "$to/$s-b" -lmstreamSPURSAT3 -DMSTREAM_SPURS=ON || return 1
        grep -q 'does not fit MSTREAM_SPURS=ON: linking mstreamSPURSAT3' "$to/$s-b.log" || { echo "$s: says nothing about the old name"; return 1; }
        expect "$all" $s "$to/$s-c" -lmstreamSPURSAT3 -DMSTREAM_SPURS=ON -DMSTREAM_ARCHIVE=mstreamSPURSAT3 || return 1
        expect "$all" $s "$to/$s-c" -lmstreamThreadAT3 -DMSTREAM_SPURS=OFF || return 1
        # a named one wins, both ways
        expect "$all" $s "$to/$s-d" "$work/my-archive.a" "-DMSTREAM_ARCHIVE=$work/my-archive.a" || return 1
        expect "$all" $s "$to/$s-d" "$work/my-archive.a" -DMSTREAM_SPURS=ON || return 1
        count=$((count + 9))
    done
}
if [[ ${1:-} == each ]]; then   # says for each sample alone whether it passes
    bad=0; all=("${names[@]}")
    for s in "${all[@]}"; do names=("$s"); cases "$SAMPLES" "$work/each" && echo "$s: ok" || bad=1; done
    exit $bad
fi
cases "$SAMPLES" "$work/real" || fail "the samples"
echo "ok   $count link commands of ${#names[@]} samples"

mutant() {  # NAME SED WHAT-MUST-BE-SAID
    local out
    mkdir "$work/$1"; cp -r "$SAMPLES/common" "$work/$1/"
    for s in "${names[@]}"; do cp -r "$SAMPLES/$s" "$work/$1/"; done
    sed -i "$2" "$work/$1/common/mstream.cmake"
    ! cmp -s "$work/$1/common/mstream.cmake" "$SAMPLES/common/mstream.cmake" || fail "mutant $1 changes nothing"
    ! out=$(cases "$work/$1" "$work/$1-b") || fail "mutant $1 was not caught"
    [[ $out == *"$3"* ]] || fail "mutant $1: another failure: ${out:0:300}"
    echo "mutant $1: caught, $(head -c 110 <<< "$out")"
}
mutant default-in-the-cache 's/set(MSTREAM_LIBRARY mstream\(SPURS\|Thread\)AT3)/set(MSTREAM_LIBRARY mstream\1AT3 CACHE STRING "")/' "does not link"
mutant old-name-wins        's/STREQUAL _mstream_other/STREQUAL "never"/' "does not link"
mutant named-one-ignored    's/set(MSTREAM_LIBRARY "${MSTREAM_ARCHIVE}")/set(_unused 1)/' "does not link"
echo "cmake-mstream-archive-test: PASS (3 mutants)"
