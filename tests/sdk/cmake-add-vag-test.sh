#!/usr/bin/env bash
# cmake-add-vag-test.sh - ps3_add_vag (cmake/ps3-self.cmake) with the real
# vagconv and mock SELF tools, in folders with spaces: the files are those of
# `vagconv build`, they are made again when the sound or the project changes
# and only then, and what cannot work stops at configure time with its name.
# Then two mutants of the helper that must be caught.
#
# Every case has a folder of its own, and JOBS of them run at once (default 1).
# A case that fails shows its log at the end.
#
# VAGCONV names the program (default: tools/target/debug/vagconv).  The build
# program is CMake's default; set CMAKE_GENERATOR for another.
set -euo pipefail
export MSBUILDDISABLENODEREUSE=1
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
PY=python3; command -v "$PY" >/dev/null 2>&1 || PY=python
exe=""; [[ ${OS:-} != Windows_NT ]] || exe=.exe
VAGCONV=${VAGCONV:-$root/tools/target/debug/vagconv$exe}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
native() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s' "$1"; fi; }
grep -q '^function(ps3_add_vag ' "$root/cmake/ps3-self.cmake" || fail "cmake/ps3-self.cmake has no ps3_add_vag"
[[ -x "$VAGCONV" ]] || fail "no vagconv: $VAGCONV"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

sdk="$work/an sdk"; mkdir -p "$sdk/bin"
# With every tool in its place CMake does not search the whole PATH for it.
for tool in sprxlinker make_self make_self_npdrm fself spu-elf-to-ppu-obj; do
    printf '#!/bin/sh\nexit 0\n' > "$sdk/bin/$tool$exe"; chmod +x "$sdk/bin/$tool$exe"
done
cp "$VAGCONV" "$sdk/bin/vagconv$exe"

wav() {  # FILE CHANNELS SEED
    "$PY" - "$1" "$2" "$3" <<'PY'
import struct, sys
path, channels, seed = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
pcm = b''.join(struct.pack('<h', (i * 97 + seed * 31) % 24000 - 12000) for i in range(560 * channels))
fmt = struct.pack('<HHIIHH', 1, channels, 48000, 96000 * channels, 2 * channels, 16)
body = b'WAVEfmt ' + struct.pack('<I', 16) + fmt + b'data' + struct.pack('<I', len(pcm)) + pcm
open(path, 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)
PY
}
wav "$work/1.wav" 1 1; wav "$work/2.wav" 2 1

# run COMMAND...: one case, beside the others.  It counts only when it came to
# its end, so a case that was killed is noticed as well.
JOBS=${JOBS:-1}
[[ $JOBS =~ ^[1-9][0-9]*$ ]] || fail "JOBS is '$JOBS', not a number from 1"
total=0; titles=()
run() {
    while (( $(jobs -rp | wc -l) >= JOBS )); do wait -n || true; done
    total=$((total + 1)); titles[total]="$*"
    ( set -e; "$@"; : > "$work/$total.ok" ) > "$work/$total.log" 2>&1 &
}
finish() {  # EXPECTED: wait for all cases and show what they said
    local i ended=0
    wait || true
    for ((i = 1; i <= total; i++)); do
        if [[ -e "$work/$i.ok" ]]; then ended=$((ended + 1)); cat "$work/$i.log"; fi
    done
    for ((i = 1; i <= total; i++)); do
        [[ -e "$work/$i.ok" ]] || { echo "---- FAILED: case $i, ${titles[i]//$work\//}"; cat "$work/$i.log"; }
    done >&2
    [[ $ended -eq $1 && $total -eq $1 ]] || fail "$ended of $total cases passed, expected $1"
    echo "ok   $ended of $1 cases, $JOBS at once"
}

# The folder of the next case.  The number keeps "tone.wav" and "TONE.WAV" apart
# on Windows, where they are one name and the cases overlap.
place() { d="$work/$((total + 1)) $1"; }

project() {  # DIR INPUT NAME [OUTPUT, as JSON]
    printf '{"project": "vag", "version": 1, "input": "%s", "output": %s, "name": "%s"}\n' "$2" "${4:-\"snd/tone.vag\"}" "$3" \
        > "$1/tone.vagproj"
}
fresh() {  # DIR CHANNELS ARGUMENTS: a project of its own
    mkdir -p "$1/in put"
    cp "$work/$2.wav" "$1/in put/tone.wav"
    project "$1" "in put/tone.wav" first
    cat > "$1/CMakeLists.txt" <<CM
cmake_minimum_required(VERSION 3.20)
project(add_vag NONE)
set(_PS3_SELF_SDK_INSTALL_PROBED TRUE)
set(_PS3_PRX_SKIP_LINK_FLAGS TRUE)
include("\${HELPERS}/ps3-self.cmake")
ps3_add_vag(tone.vagproj $3 OUTPUT_VARIABLE files)
add_custom_target(sounds ALL DEPENDS \${files})
file(WRITE "\${CMAKE_BINARY_DIR}/files.txt" "\${files}")
CM
}
helpers="$root/cmake"
configure() {  # DIR [SDK]: a warning for developers is an error, unless STRICT is empty
    # Only a newer CMake warns about REAL_PATH of a missing file: 4.3.1 does, 3.28 does not.
    cmake ${STRICT--Werror=dev} -S "$(native "$1")" -B "$(native "$1/b ld")" -DHELPERS="$(native "$helpers")" \
        -DPS3DEV="$(native "${2:-$sdk}")" -DPS3DK="$(native "${2:-$sdk}")" > "$1/configure.log" 2>&1
}
make_it() { cmake --build "$(native "$1/b ld")" > "$1/build.log" 2>&1 || { cat "$1/build.log"; return 1; }; }
same() {  # DIR FILE: equals what vagconv build makes now
    rm -rf "$1/want"
    "$VAGCONV" build --out-dir "$(native "$1/want")" "$(native "$1/tone.vagproj")" 2> /dev/null
    cmp "$1/want/snd/$2" "$1/b ld/snd/$2"
}

rebuilds() {  # the whole life of a mono project; prints what is wrong
    local d="$work/$1 dir"
    fresh "$d" 1 ""
    configure "$d" || { cat "$d/configure.log"; return 1; }
    make_it "$d" || return 1
    same "$d" tone.vag || { echo "first build"; return 1; }
    [[ $(cat "$d/b ld/files.txt") == "$(native "$d/b ld/snd/tone.vag")" ]] || { echo "OUTPUT_VARIABLE: $(cat "$d/b ld/files.txt")"; return 1; }
    local before; before=$(stat -c %y "$d/b ld/snd/tone.vag")
    sleep 1.1; make_it "$d" || return 1
    [[ $(stat -c %y "$d/b ld/snd/tone.vag") == "$before" ]] || { echo "built again without a change"; return 1; }
    sleep 1.1; wav "$d/in put/tone.wav" 1 2; make_it "$d" || return 1
    same "$d" tone.vag || { echo "a changed sound was not built"; return 1; }
    sleep 1.1; project "$d" "in put/tone.wav" second; make_it "$d" || return 1
    same "$d" tone.vag || { echo "a changed project was not built"; return 1; }
    # Another input: the rule follows it, also when only the new file changes later.
    wav "$d/other.wav" 1 3; sleep 1.1; project "$d" other.wav second; make_it "$d" || return 1
    same "$d" tone.vag || { echo "a new input was not built"; return 1; }
    sleep 1.1; wav "$d/other.wav" 1 4; make_it "$d" || return 1
    same "$d" tone.vag || { echo "a change of the new input was not built"; return 1; }
}
mono() {
    rebuilds real || fail "rebuild"
    echo "ok   mono: equal to vagconv build; made again for a new sound, project or input, and only then"
}
run mono

stereo() {
    local s="$work/stereo dir" side
    fresh "$s" 2 STEREO
    configure "$s" || { cat "$s/configure.log"; fail "stereo configure"; }
    make_it "$s" || fail "stereo build"
    for side in L R; do same "$s" "tone_$side.vag" || fail "stereo $side"; done
    [[ $(tr ';' '\n' < "$s/b ld/files.txt" | wc -l) -eq 1 && $(cat "$s/b ld/files.txt") == *tone_L.vag\;*tone_R.vag ]] || fail "stereo OUTPUT_VARIABLE"
    echo "ok   stereo: both files"
}
run stereo

# The names of a stereo pair are those of vagconv, whatever dots the name has.
names() {  # OUTPUT STEM: a build that finds its files, and OUTPUT_VARIABLE names them
    local d="$work/names ${1//\//-}" side
    fresh "$d" 2 STEREO
    project "$d" "in put/tone.wav" first "\"snd/$1\""
    configure "$d" || { cat "$d/configure.log"; return 1; }
    make_it "$d" || return 1
    for side in L R; do same "$d" "$2_$side.vag" || return 1; done
    [[ $(cat "$d/b ld/files.txt") == "$(native "$d/b ld/snd/$2_L.vag");$(native "$d/b ld/snd/$2_R.vag")" ]] \
        || { echo "OUTPUT_VARIABLE: $(cat "$d/b ld/files.txt")"; return 1; }
    # Nothing is left to do: the declared files are the ones that were made.
    local before; before=$(stat -c %y "$d/b ld/snd/$2_L.vag")
    make_it "$d" || return 1
    [[ $(stat -c %y "$d/b ld/snd/$2_L.vag") == "$before" ]] || { echo "$1: built again without a change"; return 1; }
}
stereo_names() {
    names "$1" "$2" || fail "stereo names of $1"
    echo "ok   stereo names of $1: both files, OUTPUT_VARIABLE and nothing left to do"
}
for pair in "tone.vag tone" "a.b.vag a.b" ".tone .tone" "plain plain" "..vag ." "x.y/tone x.y/tone" "x.y/.tone x.y/.tone"; do
    run stereo_names "${pair% *}" "${pair#* }"
done

says() {  # DIR WORDS... : the message of configure has them
    local d=$1 word log dir; shift
    # CMake breaks long lines: compare without white space, and without the
    # folder of the case, whose name must not stand in for the message.
    log=$(tr -d ' \r\n' < "$d/configure.log"); dir=$(native "$d"); log=${log//"${dir// /}"/}
    for word in "$@"; do
        [[ $log == *"${word// /}"* ]] \
            || { cat "$d/configure.log"; fail "$(basename "$d"): the message does not say '$word'"; }
    done
}
refuse() {  # DIR WORDS... : configure stops and names them
    if STRICT="" configure "$1" "${SDK_DIR:-$sdk}"; then fail "$1: configured, expected a refusal"; fi
    says "$@"
    echo "ok   refused: $(basename "$1")"
}
place "no input"; fresh "$d" 1 "";     rm "$d/in put/tone.wav"; run refuse "$d" "in put/tone.wav" "does not exist"
place "stereo as mono"; fresh "$d" 2 "";     run refuse "$d" "in put/tone.wav" "is stereo and makes two VAG files; add STEREO"
place "mono as stereo"; fresh "$d" 1 STEREO; run refuse "$d" "in put/tone.wav" "STEREO is given, but"
place "no sound"; fresh "$d" 1 "";     echo text > "$d/in put/tone.wav"; run refuse "$d" "in put/tone.wav" "vagconv cannot use"
place "no project"; fresh "$d" 1 "";     rm "$d/tone.vagproj"; run refuse "$d" "tone.vagproj" "does not exist"
place "damaged project"; fresh "$d" 1 "";     echo '{"input": ' > "$d/tone.vagproj"; run refuse "$d" "tone.vagproj" 'cannot read "input" in'
place "no output entry"; fresh "$d" 1 "";     echo '{"input": "in put/tone.wav"}' > "$d/tone.vagproj"; run refuse "$d" "tone.vagproj" 'cannot read "output" in'
place "unknown argument"; fresh "$d" 1 STERO; run refuse "$d" "unknown arguments: STERO"
# An output that vagconv refuses for its path stops before there is a build
# file: otherwise CMake declares a file outside the folder, and clean deletes it.
# Each name goes to vagconv as well, so that the two rules cannot drift apart.
bad_output() {  # OUTPUT-AS-JSON REASON: both programs name the entry and give the reason
    local json=$1 why=$2 rc=0 log dir
    local d="$work/case $total"
    fresh "$d" 1 ""; project "$d" "${INPUT:-in put/tone.wav}" first "$json"
    echo keep > "$d/keep.vag"       # where "../keep.vag" leads from the build folder
    if STRICT="" configure "$d"; then
        cmake --build "$(native "$d/b ld")" --target clean > "$d/clean.log" 2>&1 || true
        [[ -e "$d/keep.vag" ]] || fail "output $json: configured, and clean DELETED keep.vag outside the build folder"
        fail "output $json: configured, expected a refusal"
    fi
    says "$d" "tone.vagproj" '"output" in' "$why"
    [[ $(cat "$d/keep.vag") == keep && ! -e "$d/b ld/build.ninja" && ! -e "$d/b ld/Makefile" ]] \
        || fail "output $json: a build file was written"
    [[ -z ${CMAKE_ONLY:-} ]] || { echo "ok   refused: output $json"; return; }
    "$VAGCONV" build --out-dir "$(native "$d/want")" "$(native "$d/tone.vagproj")" > "$d/vagconv.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || fail "output $json: vagconv takes it (exit $rc), ps3_add_vag does not"
    log=$(cat "$d/vagconv.log"); dir=$(native "$d"); log=${log//"$dir"/}
    [[ $log == *'"output"'* || $log == *"the output"* ]] && [[ $log == *"$why"* ]] \
        || fail "output $json: vagconv refused something else: $log"
    echo "ok   refused: output $json, by vagconv for the same reason"
}
run bad_output '"../keep.vag"' "leaves the output folder"
run bad_output '"snd/../../keep.vag"' "leaves the output folder"
run bad_output '"snd/.."' "leaves the output folder"
run bad_output '"/keep.vag"' "is an absolute path"
run bad_output '"C:/keep.vag"' "is an absolute path"
run bad_output '"C:x.vag"' "is an absolute path"
run bad_output '"snd\\\\keep.vag"' "has a backslash"
run bad_output '""' "has an empty name"
run bad_output '"snd//keep.vag"' "has an empty name"
run bad_output '"snd/"' "has an empty name"
run bad_output '"."' "names a folder, not a file"
run bad_output '"snd/."' "names a folder, not a file"
run bad_output '"a?.vag"' "Windows does not allow in a name"
run bad_output '"a\nkeep.vag"' "Windows does not allow in a name"
run bad_output '"snd./keep.vag"' "has a name that ends with a dot or a space"
run bad_output '"keep.vag "' "has a name that ends with a dot or a space"
run bad_output '"snd/nul.vag"' "stands for a device on Windows"
run bad_output '"Com1"' "stands for a device on Windows"
run bad_output '5' "a text"
run bad_output '["keep.vag"]' "a text"
run bad_output 'null' "a text"
# The sound or the project by its name in the project: refused whatever the
# folder of the output is.
run bad_output '"in put/tone.wav"' "is an input and the output"
run bad_output '"in put/./TONE.WAV"' "is an input and the output"
INPUT="./in put/tone.wav" run bad_output '"in put/tone.wav"' "is an input and the output"
run bad_output '"tone.vagproj"' "is the project file itself"
run bad_output '"./Tone.VAGPROJ"' "is the project file itself"
# vagconv can write these, but a list of CMake cannot hold them.
CMAKE_ONLY=1 run bad_output '"a;keep.vag"' "which CMake cannot keep in a list of files"
CMAKE_ONLY=1 run bad_output '"a[keep.vag"' "which CMake cannot keep in a list of files"
# Names that look similar and are fine.
good_output() {
    local d="$work/good $1"
    fresh "$d" 1 ""; project "$d" "in put/tone.wav" first "\"snd/$1\""
    configure "$d" || { cat "$d/configure.log"; fail "output $1 was refused"; }
    make_it "$d" || fail "output $1: build"
    same "$d" "$1" || fail "output $1"
    echo "ok   taken: $1"
}
for good in com10.vag nullify.vag a..b.vag ...x.vag; do run good_output "$good"; done
place "a list as input"; fresh "$d" 1 ""; echo '{"input": ["a.wav"], "output": "a.vag"}' > "$d/tone.vagproj"; run refuse "$d" "tone.vagproj" '"input" in' "is not a text"
# A semicolon in the path of the sound, the project or OUT_DIR.
place "semicolon in the sound"; fresh "$d" 1 ""; cp "$d/in put/tone.wav" "$d/a;b.wav"
project "$d" "a;b.wav" first; run refuse "$d" "a;b.wav, the input of" "has a semicolon"
place "semicolon in the project"; fresh "$d" 1 ""; mv "$d/tone.vagproj" "$d/a;b.vagproj"
sed -i 's/ps3_add_vag(tone.vagproj/ps3_add_vag("a;b.vagproj"/' "$d/CMakeLists.txt"; run refuse "$d" "a;b.vagproj has a semicolon"
place "semicolon in OUT_DIR"; fresh "$d" 1 'OUT_DIR "a;b"'; run refuse "$d" "a;b has a semicolon"
place "bracket in OUT_DIR"; fresh "$d" 2 'STEREO OUT_DIR "a[b"'; run refuse "$d" "CMake cannot keep the paths in" "a[b in a list"

# OUT_DIR is the folder of the sound: the output must not be the sound or the
# project, or clean would delete it.
for own in tone.wav TONE.WAV ./tone.wav; do
    place "onto ${own//\//-}"; fresh "$d" 1 "OUT_DIR \"\${CMAKE_CURRENT_SOURCE_DIR}/in put\""
    project "$d" "in put/tone.wav" first "\"$own\""; run refuse "$d" '"output" in' "tone.vagproj" "which is the input"
done
place "onto the stereo sound"; fresh "$d" 2 "STEREO OUT_DIR \"\${CMAKE_CURRENT_SOURCE_DIR}/in put\""
mv "$d/in put/tone.wav" "$d/in put/tone_L.vag"      # WAV bytes: vagconv goes by content
project "$d" "in put/tone_L.vag" first '"tone.vag"'; run refuse "$d" '"output" in' "tone_L.vag, which is the input"
place "onto the project"; fresh "$d" 1 "OUT_DIR \"\${CMAKE_CURRENT_SOURCE_DIR}/..\""
project "$d" "in put/tone.wav" first "\"$(basename "$d")/tone.vagproj\""; run refuse "$d" '"output" in' "tone.vagproj, which is the project file"

# Neither the SDK nor tools/target beside the helpers has a vagconv.
bare="$work/bare"; mkdir "$bare"; cp -r "$root/cmake" "$bare/cmake"
none="$work/sdk without"; cp -r "$sdk" "$none"; rm "$none/bin/vagconv$exe"
place "no vagconv"; fresh "$d" 1 ""; helpers="$bare/cmake" SDK_DIR=$none run refuse "$d" "vagconv" "not found" "cargo build"
if [[ -z $exe ]]; then      # a program without `build`; a script cannot stand in for an .exe
    old="$work/sdk old"; cp -r "$none" "$old"
    printf '#!/bin/sh\necho "usage: vagconv encode | decode | info"\n' > "$old/bin/vagconv"; chmod +x "$old/bin/vagconv"
    place "old vagconv"; fresh "$d" 1 ""; SDK_DIR=$old run refuse "$d" "too old" "vagconv" "build"
fi

mutant() {  # NAME OLD NEW
    local out rc=0 helpers="$work/mutant $1/cmake"
    mkdir "$work/mutant $1"; cp -r "$root/cmake" "$helpers"
    "$PY" - "$helpers/ps3-self.cmake" "$2" "$3" <<'PY'
import sys
path, old, new = sys.argv[1:4]
t = open(path, encoding='utf-8', newline='').read()
if t.count(old) != 1:
    sys.exit('mutant anchor not found exactly once: ' + old)
open(path, 'w', encoding='utf-8', newline='').write(t.replace(old, new))
PY
    out=$(rebuilds "$1" 2>&1) || rc=$?
    [[ $rc -ne 0 ]] || fail "mutant $1 was not caught"
    echo "mutant $1: caught, $(tail -1 <<< "$out")"
}
run mutant no-sound-depends 'DEPENDS "${_project}" "${_input}" "${PS3_TOOL_vagconv}"' 'DEPENDS "${_project}" "${PS3_TOOL_vagconv}"'
run mutant no-configure-depends 'CMAKE_CONFIGURE_DEPENDS "${_project}" "${_input}"' 'CMAKE_CONFIGURE_DEPENDS "${_input}"'
expected=62; [[ $exe ]] || expected=63     # old vagconv
finish $expected
echo "cmake-add-vag-test: PASS"
