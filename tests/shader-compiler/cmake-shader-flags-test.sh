#!/usr/bin/env bash
# ps3_add_cg_shader_rsxcgc: FLAGS reach the compiler for that shader alone, and
# NAME lets one source be built twice.  The outputs must be the files that the
# compiler writes when it is called by hand.
# usage: cmake-shader-flags-test.sh <rsx-cg-compiler>
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
compiler=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
native() { if command -v cygpath > /dev/null; then cygpath -m "$1"; else printf '%s' "$1"; fi; }

# The texture reads keep the default from taking the --simplify-all build by
# itself: it does so only with more than 8 cycles for each read.
{
    echo 'float4 f(float4 c, uniform float s, uniform float a) { return (c * s + a) * c.yzwx; }'
    echo 'float4 main(float4 c : COLOR, float2 t : TEXCOORD0, uniform sampler2D s) : COLOR {'
    for i in 1 2 3 4; do echo "    c += tex2D(s, t * $i.5);"; done
    for _ in 1 2 3 4 5 6 7 8 9 10 11 12; do echo '    c = f(c, 1.0, 0.0);'; done
    echo '    return c; }'
} > "$work/many.fcg"
cat > "$work/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.19)
project(flags NONE)
set(PS3_TOOL_rsxcgc "$(native "$compiler")" CACHE FILEPATH "" FORCE)
# No program is linked here, so neither the host tools nor an SDK are needed.
set(_PS3_SELF_TOOLS_PROBED TRUE)
set(_PS3_SELF_SDK_INSTALL_PROBED TRUE)
include("$(native "$repo")/cmake/ps3-self.cmake")
function(ps3_bin2s target file)
    set_property(GLOBAL APPEND PROPERTY shader_files "\${file}")
endfunction()
add_custom_target(app)
ps3_add_cg_shader_rsxcgc(app many.fcg)
ps3_add_cg_shader_rsxcgc(app many.fcg NAME many_all FLAGS --simplify-all)
get_property(files GLOBAL PROPERTY shader_files)
add_custom_target(shaders ALL DEPENDS \${files})
EOF
if command -v ninja > /dev/null; then generator="Ninja"
elif command -v make > /dev/null; then generator="Unix Makefiles"
else echo "cmake-shader-flags: needs ninja or make"; exit 1; fi
export PS3DEV=${PS3DEV:-$(native "$work")} PS3DK=${PS3DK:-$(native "$work")}
cmake -G "$generator" -S "$(native "$work")" -B "$(native "$work/build")" > "$work/log" 2>&1 &&
    cmake --build "$(native "$work/build")" >> "$work/log" 2>&1 || { cat "$work/log"; echo "cmake-shader-flags: the project does not build"; exit 1; }

"$compiler" -p sce_fp_rsx --emit-container "$(native "$work/plain.fpo")" "$(native "$work/many.fcg")" > /dev/null
"$compiler" --simplify-all -p sce_fp_rsx --emit-container "$(native "$work/all.fpo")" "$(native "$work/many.fcg")" > /dev/null
if cmp -s "$work/plain.fpo" "$work/all.fpo"; then echo "cmake-shader-flags: control: the option changes nothing here"; exit 1; fi
cmp "$work/plain.fpo" "$work/build/shaders/many.fpo"
cmp "$work/all.fpo" "$work/build/shaders/many_all.fpo"
echo "cmake-shader-flags: PASS"
