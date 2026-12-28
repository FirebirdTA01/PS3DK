#!/usr/bin/env bash
# An unknown semantic on the ENTRY function is refused in the front end.
#
# Measured against the established compiler: 100 semantic names in 10 places,
# both stages.  The known set is per stage and compared without case and
# without a trailing digit run (TEXCOORD3 and texcoord are TEXCOORD).  Every
# other name - SV_POSITION, SV_TARGET, FOO, VPOS, VFACE, and the stage-
# crossing names like NORMAL (fragment) or DEPTH (vertex) - is refused on the
# entry function with one error per name, exit 1 and no container.  A uniform
# parameter and a helper function's parameters are NOT refused: the
# established compiler accepts those.  An unused entry parameter with an
# unknown semantic is refused too.
#
# The per-stage tables live in src/cg_frontend/frontend/semantic.cpp.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

if [[ -z "$compiler" ]]; then
    compiler="$repo_root/tools/rsx-cg-compiler/build/rsx-cg-compiler"
fi
[[ -x "$compiler" ]] || fail "rsx-cg-compiler not executable: $compiler"

work="${TMPDIR:-/tmp}/ps3dk-entry-unknown-semantic-test.$$"
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT

# run <profile> <source-file> <out> : echoes the exit status
run() {
    local profile="$1" src="$2" out="$3"
    rm -f "$out"
    set +e
    (
        ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
        timeout "${PS3TC_SHADER_TEST_TIMEOUT:-20s}" "$compiler" \
            -p "$profile" --emit-container "$out" "$src"
    ) >"$out.log" 2>&1
    local status=$?
    set -e
    printf '%s' "$status"
}

# expect_refuse <profile> <body> <on-name> <semantic> <label>
expect_refuse() {
    local profile="$1" body="$2" on_name="$3" semantic="$4" label="$5"
    local src="$work/case.cg" out="$work/case.bin"
    printf '%s' "$body" > "$src"
    local status
    status="$(run "$profile" "$src" "$out")"
    [[ "$status" == 1 ]] || {
        tail -n 5 "$out.log" >&2
        fail "$label: exited $status, expected exactly 1 (124 is a timeout, a signal is a crash)"
    }
    [[ -f "$out" ]] && fail "$label: refused but still wrote a container"
    grep -qF "error: unknown semantic '$semantic' on '$on_name'" "$out.log" || {
        grep -E ': error: ' "$out.log" >&2
        fail "$label: expected <unknown semantic '$semantic' on '$on_name'>"
    }
    local errors
    errors="$(grep -cE ': error: ' "$out.log" || true)"
    [[ "$errors" == 1 ]] || {
        grep -E ': error: ' "$out.log" >&2
        fail "$label: $errors diagnostics; the contract is exactly one per unknown name"
    }
}

# known_name <status> <label>: a container, or a refusal by a later step.
known_name() {
    local status="$1" label="$2"
    grep -qF "error: unknown semantic" "$out.log" && fail "$label: a known name was refused as unknown"
    grep -qF "cannot be used for an" "$out.log" && fail "$label: a name was refused in a right place"
    grep -qF "has a number that is too large" "$out.log" && fail "$label: a right number was refused"
    if [[ "$status" == 0 ]]; then
        [[ -s "$out" ]] || fail "$label: no container"
    else
        [[ "$status" == 1 && ! -f "$out" ]] || fail "$label: exited $status, or left a container"
        grep -q "error[: ]" "$out.log" || fail "$label: refused without a message"
    fi
}

# expect_accept <profile> <body> <label>
expect_accept() {
    local profile="$1" body="$2" label="$3"
    local src="$work/case.cg" out="$work/case.bin"
    printf '%s' "$body" > "$src"
    local status
    status="$(run "$profile" "$src" "$out")"
    [[ "$status" == 0 ]] || {
        tail -n 5 "$out.log" >&2
        fail "$label: exited $status, expected 0"
    }
    [[ -s "$out" ]] || fail "$label: accepted but wrote no container"
    rm -f "$out" "$out.log"
}

# expect_place_refuse <profile> <body> <on-name> <semantic> <direction> <label>
# A semantic that IS known on the stage but used in the wrong place: an input
# or an output.  For an inout parameter it is the place that is wrong, and the
# input if both are.
expect_place_refuse() {
    local profile="$1" body="$2" on_name="$3" semantic="$4" direction="$5" label="$6"
    local src="$work/case.cg" out="$work/case.bin"
    printf '%s' "$body" > "$src"
    local status
    status="$(run "$profile" "$src" "$out")"
    [[ "$status" == 1 ]] || {
        tail -n 5 "$out.log" >&2
        fail "$label: exited $status, expected exactly 1"
    }
    [[ -f "$out" ]] && fail "$label: refused but still wrote a container"
    grep -qF "error: semantic '$semantic' cannot be used for an $direction, on '$on_name'" "$out.log" || {
        grep -E ': error: ' "$out.log" >&2
        fail "$label: expected <semantic '$semantic' cannot be used for an $direction, on '$on_name'>"
    }
    local errors
    errors="$(grep -cE ': error: ' "$out.log" || true)"
    [[ "$errors" == 1 ]] || {
        grep -E ': error: ' "$out.log" >&2
        fail "$label: $errors diagnostics; the contract is exactly one"
    }
}

FP=sce_fp_rsx
VP=sce_vp_rsx

# ---- the five places of the entry function, both stages --------------------
# An in parameter, used.
expect_refuse "$FP" 'float4 main(float4 p : SV_POSITION) : COLOR { return p; }' \
    p SV_POSITION 'fp in-parameter, used'
expect_refuse "$VP" 'float4 main(float4 p : SV_POSITION) : POSITION { return p; }' \
    p SV_POSITION 'vp in-parameter, used'
# An in parameter, never read: still refused.
expect_refuse "$FP" 'float4 main(float4 unused : SV_POSITION) : COLOR { return 1; }' \
    unused SV_POSITION 'fp in-parameter, unused'
expect_refuse "$VP" 'float4 main(float4 unused : SV_POSITION) : POSITION { return 1; }' \
    unused SV_POSITION 'vp in-parameter, unused'
# An out parameter.
expect_refuse "$FP" 'void main(float4 p : TEXCOORD0, out float4 o : SV_TARGET) { o = p; }' \
    o SV_TARGET 'fp out-parameter'
expect_refuse "$VP" 'void main(float4 p : TEXCOORD0, out float4 o : SV_TARGET) { o = p; }' \
    o SV_TARGET 'vp out-parameter'
# An inout parameter.
expect_refuse "$FP" 'void main(inout float4 o : SV_TARGET) { o = 1; }' \
    o SV_TARGET 'fp inout-parameter'
expect_refuse "$VP" 'void main(inout float4 o : SV_TARGET) { o = 1; }' \
    o SV_TARGET 'vp inout-parameter'
# The function result.
expect_refuse "$FP" 'float4 main(float4 p : TEXCOORD0) : SV_TARGET { return p; }' \
    main SV_TARGET 'fp function result'
expect_refuse "$VP" 'float4 main(float4 p : TEXCOORD0) : SV_TARGET { return p; }' \
    main SV_TARGET 'vp function result'
# A member of a struct parameter.
expect_refuse "$FP" 'struct S { float4 m : SV_POSITION; }; float4 main(S s) : COLOR { return s.m; }' \
    s.m SV_POSITION 'fp struct parameter member'
expect_refuse "$VP" 'struct S { float4 m : SV_POSITION; }; float4 main(S s) : POSITION { return s.m; }' \
    s.m SV_POSITION 'vp struct parameter member'
# A member of a struct result.
expect_refuse "$FP" 'struct O { float4 m : SV_POSITION; }; O main(float4 p : TEXCOORD0) { O o; o.m = p; return o; }' \
    main.m SV_POSITION 'fp struct result member'
expect_refuse "$VP" 'struct O { float4 m : SV_POSITION; }; O main(float4 p : TEXCOORD0) { O o; o.m = p; return o; }' \
    main.m SV_POSITION 'vp struct result member'

# ---- the unknown names, both stages --------------------------------------
# Unknown in both stages.
for name in SV_POSITION SV_TARGET FOO VPOS VFACE; do
    expect_refuse "$FP" "float4 main(float4 p : $name) : COLOR { return p; }" \
        p "$name" "fp unknown $name"
    expect_refuse "$VP" "float4 main(float4 p : $name) : POSITION { return p; }" \
        p "$name" "vp unknown $name"
done
# Unknown in the fragment stage only (known in the vertex stage).
for name in NORMAL TANGENT DIFFUSE SPECULAR ATTR; do
    expect_refuse "$FP" "float4 main(float4 p : $name) : COLOR { return p; }" \
        p "$name" "fp fragment-only unknown $name"
done
# Unknown in the vertex stage only (known in the fragment stage).
for name in DEPTH FACE; do
    expect_refuse "$VP" "float4 main(float4 p : $name) : POSITION { return p; }" \
        p "$name" "vp vertex-only unknown $name"
done

# ---- the comparison rules ------------------------------------------------
# Without case: sv_position is SV_POSITION.
expect_refuse "$FP" 'float4 main(float4 p : sv_position) : COLOR { return p; }' \
    p sv_position 'fp lower-case unknown'
# Without a trailing digit run: TEXCOORD is TEXCOORD0, so TEXCOORD compiles.
# Digits at the end do not make a name known; the message has the name as written.
expect_accept "$FP" 'float4 main(float4 p : TEXCOORD) : COLOR { return p; }' \
    'fp TEXCOORD without a digit run'
expect_refuse "$FP" 'float4 main(float4 p : SV_POSITION0) : COLOR { return p; }' \
    p SV_POSITION0 'fp SV_POSITION0'

# ---- the controls that must not move ---------------------------------------
# A uniform parameter with an unknown semantic compiles: the established
# compiler accepts it.
expect_accept "$FP" 'float4 main(uniform float4 u : SV_POSITION) : COLOR { return u; }' \
    'fp uniform parameter unknown semantic'
expect_accept "$VP" 'float4 main(uniform float4 u : SV_POSITION) : POSITION { return u; }' \
    'vp uniform parameter unknown semantic'
# A helper function's parameters are not the entry function's.
expect_accept "$FP" 'float4 h(float4 v : SV_POSITION) { return v; } float4 main(float4 p : TEXCOORD0) : COLOR { return h(p); }' \
    'fp helper parameter unknown semantic'
expect_accept "$VP" 'float4 h(float4 v : SV_POSITION) { return v; } float4 main(float4 p : TEXCOORD0) : POSITION { return h(p); }' \
    'vp helper parameter unknown semantic'

# ---- uniform and sampler parameters are skipped whole -----------------------
# A uniform struct parameter with an unknown member semantic is accepted, the
# member included (measured: the established compiler accepts it).
expect_accept "$FP" 'struct S{float4 k:FOO;}; float4 main(uniform S s) : COLOR { return s.k; }' \
    'fp uniform struct parameter member unknown semantic'
expect_accept "$VP" 'struct S{float4 k:FOO;}; float4 main(uniform S s) : POSITION { return s.k; }' \
    'vp uniform struct parameter member unknown semantic'
# A uniform struct member with an unknown semantic is skipped.
expect_accept "$FP" 'struct S{uniform float4 k:FOO;float4 t:TEXCOORD1;}; float4 main(S s) : COLOR { return s.t; }' \
    'fp uniform struct member unknown semantic'
expect_accept "$VP" 'struct S{uniform float4 k:FOO;float4 t:TEXCOORD1;}; float4 main(S s) : POSITION { return s.t; }' \
    'vp uniform struct member unknown semantic'
# A sampler struct member is skipped (a sampler cannot be a varying).
expect_accept "$FP" 'struct S{sampler2D k:FOO;float4 t:TEXCOORD1;}; float4 main(S s) : COLOR { return s.t; }' \
    'fp sampler struct member unknown semantic'
expect_accept "$VP" 'struct S{sampler2D k:FOO;float4 t:TEXCOORD1;}; float4 main(S s) : POSITION { return s.t; }' \
    'vp sampler struct member unknown semantic'
# A sampler entry parameter is uniform domain even without the keyword.
expect_accept "$FP" 'float4 main(sampler2D s:FOO) : COLOR { return 1; }' \
    'fp sampler entry parameter unknown semantic'
expect_accept "$VP" 'float4 main(sampler2D s:FOO) : POSITION { return 1; }' \
    'vp sampler entry parameter unknown semantic'
# A nested struct inside a uniform parameter is skipped, members included.
expect_accept "$FP" 'struct I{float4 k:FOO;};struct S{I i;}; float4 main(uniform S s) : COLOR { return s.i.k; }' \
    'fp uniform nested struct unknown semantic'
expect_accept "$VP" 'struct I{float4 k:FOO;};struct S{I i;}; float4 main(uniform S s) : POSITION { return s.i.k; }' \
    'vp uniform nested struct unknown semantic'

# ---- nested structs and array parameters are walked into --------------------
# A nested struct's member is named by its full path, even when unused.
expect_refuse "$FP" 'struct I{float4 k:FOO;};struct S{I i;float4 t:TEXCOORD1;}; float4 main(S s) : COLOR { return s.i.k; }' \
    s.i.k FOO 'fp nested struct member'
expect_refuse "$VP" 'struct I{float4 k:FOO;};struct S{I i;float4 t:TEXCOORD1;}; float4 main(S s) : POSITION { return s.i.k; }' \
    s.i.k FOO 'vp nested struct member'
expect_refuse "$FP" 'struct I{float4 k:FOO;};struct S{I i;float4 t:TEXCOORD1;}; float4 main(S s) : COLOR { return s.t; }' \
    s.i.k FOO 'fp nested struct member, unused'
expect_refuse "$VP" 'struct I{float4 k:FOO;};struct S{I i;float4 t:TEXCOORD1;}; float4 main(S s) : POSITION { return s.t; }' \
    s.i.k FOO 'vp nested struct member, unused'
# A nested struct in the result, named by its full path.
expect_refuse "$FP" 'struct I{float4 k:FOO;};struct S{I i;}; S main(float4 p:TEXCOORD0) { S s; s.i.k=p; return s; }' \
    main.i.k FOO 'fp nested struct in result'
expect_refuse "$VP" 'struct I{float4 k:FOO;};struct S{I i;}; S main(float4 p:TEXCOORD0) { S s; s.i.k=p; return s; }' \
    main.i.k FOO 'vp nested struct in result'
# An array of structs is walked into through its element type.
expect_refuse "$FP" 'struct S{float4 k:FOO;float4 t:TEXCOORD1;}; float4 main(S s[2]) : COLOR { return s[0].k; }' \
    s.k FOO 'fp array of struct member'
expect_refuse "$VP" 'struct S{float4 k:FOO;float4 t:TEXCOORD1;}; float4 main(S s[2]) : POSITION { return s[0].k; }' \
    s.k FOO 'vp array of struct member'

# Any name is accepted on an array, a matrix or a sampler array, as a parameter
# or in a struct; the structs in an array are checked.  `register0` is a name
# like any other, `register(C5)` is not a semantic.
for stage in "$FP COLOR" "$VP POSITION"; do
    read -r profile result <<< "$stage"
    for parameter in 'float4 a[2] : FOO' 'float a[2] : FOO' 'float4x4 a : FOO' 'sampler2D a[2] : FOO' \
                     'uniform float4 a : register(C5)'; do
        expect_accept "$profile" "float4 main($parameter) : $result { return 1; }" "$profile $parameter"
    done
    for member in 'float4 a[2] : FOO' 'float4x4 a : FOO'; do
        expect_accept "$profile" "struct S { $member; }; float4 main(S s) : $result { return 1; }" "$profile member $member"
    done
    expect_accept "$profile" "struct S { float4 x : $result; }; S main(float4 a : TEXCOORD0) : FOO { S s; s.x = a; return s; }" \
        "$profile name on a struct result"
    expect_accept "$profile" "struct S { float4 x : TEXCOORD1; }; float4 main(S s[2] : FOO) : $result { return 1; }" \
        "$profile name on an array of structs"
    for member in 'float4 v[2] : FOO' 'float4x4 v : FOO'; do
        expect_accept "$profile" "struct S { float4 x : $result; $member; }; S main(float4 a : TEXCOORD0) { S s; s.x = a; return s; }" \
            "$profile result member $member"
    done
    expect_refuse "$profile" "struct S { float4 x : FOO; }; struct T { S q[2]; }; float4 main(T t) : $result { return 1; }" \
        t.q.x FOO "$profile array of structs in T"
    expect_refuse "$profile" "float4 main(float4 a : register0) : $result { return 1; }" a register0 "$profile register0"
    expect_refuse "$profile" "struct I { float4 k : FOO; }; struct S { I i[2]; }; float4 main(S s) : $result { return 1; }" \
        s.i.k FOO "$profile array of structs in a struct"
done

# Every name in each place where it may stand passes the front end.  Some are
# refused later by the back end; that is a different check.
allowed() {
    local profile="$1" source="$2" name status src="$work/case.cg" out="$work/case.bin"
    shift 2
    for name in "$@"; do
        printf '%s' "${source//NAME/$name}" > "$src"
        status="$(run "$profile" "$src" "$out")"
        known_name "$status" "$profile $name in: $source"
        rm -f "$out" "$out.log"
    done
}
allowed "$VP" 'float4 main(float4 p : NAME) : POSITION { return p; }' POSITION COLOR DIFFUSE SPECULAR FOGCOORD PSIZE \
    TEXCOORD NORMAL TANGENT BINORMAL BLENDWEIGHT BLENDINDICES TESSFACTOR ATTR
allowed "$FP" 'float4 main(float4 p : NAME) : COLOR { return p; }' POSITION HPOS COLOR COL BCOL FOG FOGC FOGFRAC FOGP \
    PSIZE PSIZ TEXCOORD TEX WPOS FACE CLP
for source in 'void main(out float4 o : NAME) { o = 1; }' 'float4 main() : NAME { return 1; }'; do
    allowed "$VP" "$source" POSITION HPOS COLOR COL BCOL FOG FOGC FOGP PSIZE PSIZ TEXCOORD TEX WPOS CLP
    allowed "$FP" "$source" COLOR COL DEPTH DEPR
done

# ---- a known name in the wrong place --------------------------------------
# A semantic that IS known on the stage can still be refused for the place it
# is used in: a vertex input, a vertex output, a fragment input, a fragment
# output (measured on the established compiler).  An inout parameter is both
# an input and an output.  The tables live in semantic.cpp.
#
# Vertex INPUT place.
for name in HPOS COL BCOL FOG FOGC FOGP PSIZ TEX TEXUNIT WPOS CLP C; do
    expect_place_refuse "$VP" "float4 main(float4 p : $name) : POSITION { return p; }" \
        p "$name" input "vp input $name"
done
# Vertex OUTPUT place.
for name in DIFFUSE SPECULAR FOGCOORD TEXUNIT NORMAL TANGENT BINORMAL BLENDWEIGHT BLENDINDICES TESSFACTOR ATTR C; do
    expect_place_refuse "$VP" "void main(out float4 o : $name) { o = 1; }" \
        o "$name" output "vp output $name"
    expect_place_refuse "$VP" "float4 main() : $name { return 1; }" \
        main "$name" output "vp result $name"
done
# Fragment INPUT place.
for name in DEPTH DEPR TEXUNIT C; do
    expect_place_refuse "$FP" "float4 main(float4 p : $name) : COLOR { return p; }" \
        p "$name" input "fp input $name"
done
# Fragment OUTPUT place.
for name in POSITION HPOS BCOL FOG FOGC FOGFRAC FOGP PSIZE PSIZ TEXCOORD TEX TEXUNIT WPOS FACE CLP C; do
    expect_place_refuse "$FP" "void main(out float4 o : $name) { o = 1; }" \
        o "$name" output "fp output $name"
    expect_place_refuse "$FP" "float4 main() : $name { return 1; }" \
        main "$name" output "fp result $name"
done
# An inout parameter is both: the check names the direction whose table has
# the name, and the input when both have it.
expect_place_refuse "$VP" "void main(inout float4 a : NORMAL, out float4 q : POSITION) { q = a; }" \
    a NORMAL output "vp inout is both (NORMAL)"
expect_place_refuse "$VP" "void main(inout float4 a : DIFFUSE, out float4 q : POSITION) { q = a; }" \
    a DIFFUSE output "vp inout is both (DIFFUSE)"
expect_place_refuse "$FP" "void main(inout float4 a : DEPTH, out float4 q : COLOR0) { q = a; }" \
    a DEPTH input "fp inout is both (DEPTH)"
expect_place_refuse "$FP" "void main(inout float4 a : POSITION, out float4 q : COLOR0) { q = a; }" \
    a POSITION output "fp inout is both (POSITION)"
# A struct parameter's members are inputs, a struct result's members are outputs.
expect_place_refuse "$VP" "struct S { float4 k : COL; }; float4 main(S s) : POSITION { return s.k; }" \
    s.k COL input "vp struct parameter member is an input"
expect_place_refuse "$FP" "struct S { float4 k : DEPTH; }; float4 main(S s) : COLOR { return s.k; }" \
    s.k DEPTH input "fp struct parameter member is an input"
expect_place_refuse "$VP" "struct O { float4 k : NORMAL; }; O main(float4 p : TEXCOORD0) { O o; o.k = p; return o; }" \
    main.k NORMAL output "vp struct result member is an output"
expect_place_refuse "$FP" "struct O { float4 k : POSITION; }; O main(float4 p : TEXCOORD0) { O o; o.k = p; return o; }" \
    main.k POSITION output "fp struct result member is an output"
# An unused or never-written member is refused too.
expect_place_refuse "$VP" "struct S { float4 k : COL; float4 t : TEXCOORD1; }; float4 main(S s) : POSITION { return s.t; }" \
    s.k COL input "vp unused struct member"
expect_place_refuse "$FP" "struct O { float4 k : POSITION; }; O main(float4 p : TEXCOORD0) { O o; return o; }" \
    main.k POSITION output "fp unwritten result member"
# The members of an out or inout struct parameter go the way of the parameter.
expect_place_refuse "$VP" "struct S { float4 k : NORMAL; }; void main(out S s, out float4 q : POSITION) { s.k = 1; q = 1; }" \
    s.k NORMAL output "vp out struct member"
expect_place_refuse "$FP" "struct S { float4 k : TEXCOORD0; }; void main(inout S s, out float4 q : COLOR) { q = s.k; }" \
    s.k TEXCOORD0 output "fp inout struct member"
# A uniform and a sampler parameter keep a name that an input may not have.
expect_accept "$VP" "float4 main(float4 p : POSITION, uniform float4 u : COL) : POSITION { return p * u; }" "vp uniform COL"
expect_accept "$FP" "float4 main(float2 p : TEXCOORD0, uniform float4 u : DEPTH) : COLOR { return p.xyxy * u; }" "fp uniform DEPTH"
expect_accept "$FP" "float4 main(float2 p : TEXCOORD0, sampler2D s : DEPTH) : COLOR { return tex2D(s, p); }" "fp sampler DEPTH"

# ---- a number that is too large for the place ------------------------------
# expect_number_refuse <profile> <body> <on-name> <semantic> <direction> <highest>
expect_number_refuse() {
    local profile="$1" body="$2" on_name="$3" semantic="$4" direction="$5" highest="$6"
    local src="$work/case.cg" out="$work/case.bin" label="$1 $4 as an $5" status errors
    printf '%s' "$body" > "$src"
    status="$(run "$profile" "$src" "$out")"
    [[ "$status" == 1 ]] || { tail -n 5 "$out.log" >&2; fail "$label: exited $status, expected exactly 1"; }
    [[ -f "$out" ]] && fail "$label: refused but still wrote a container"
    grep -qF "error: semantic '$semantic' has a number that is too large for an $direction (highest $highest), on '$on_name'" \
        "$out.log" || { tail -n 5 "$out.log" >&2; fail "$label: another message"; }
    errors="$(grep -cE ': error: ' "$out.log" || true)"
    [[ "$errors" == 1 ]] || fail "$label: $errors diagnostics; the contract is exactly one"
}

# numbers <profile> <source> <on-name> <direction> NAME:HIGHEST...: the highest
# number passes this check and the next one does not.
numbers() {
    local profile="$1" source="$2" on_name="$3" direction="$4" entry name highest
    shift 4
    for entry in "$@"; do
        name="${entry%:*}" highest="${entry#*:}"
        allowed "$profile" "$source" "$name$highest"
        expect_number_refuse "$profile" "${source//NAME/$name$((highest + 1))}" "$on_name" "$name$((highest + 1))" \
            "$direction" "$highest"
    done
}
numbers "$VP" 'float4 main(float4 p : NAME) : POSITION { return p; }' p input ATTR:15 TEXCOORD:7 COLOR:1 POSITION:0 \
    NORMAL:0 DIFFUSE:0 SPECULAR:0 FOGCOORD:0 PSIZE:0 TANGENT:0 BINORMAL:0 BLENDWEIGHT:0 BLENDINDICES:0 TESSFACTOR:0
numbers "$FP" 'float4 main(float4 p : NAME) : COLOR { return p; }' p input TEXCOORD:9 TEX:9 CLP:5 COLOR:1 COL:1 BCOL:1 \
    WPOS:0 FOG:0 FOGC:0 FOGFRAC:0 FOGP:0 FACE:0 POSITION:0 HPOS:0 PSIZE:0 PSIZ:0
vertex_outputs=(TEXCOORD:9 TEX:9 CLP:5 COLOR:1 COL:1 BCOL:1 POSITION:0 HPOS:0 FOG:0 FOGC:0 FOGP:0 PSIZE:0 PSIZ:0 WPOS:0)
numbers "$VP" 'void main(out float4 o : NAME) { o = 1; }' o output "${vertex_outputs[@]}"
numbers "$VP" 'float4 main() : NAME { return 1; }' main output "${vertex_outputs[@]}"
numbers "$FP" 'void main(out float4 o : NAME) { o = 1; }' o output COLOR:3 COL:3 DEPTH:0 DEPR:0
numbers "$FP" 'float4 main() : NAME { return 1; }' main output COLOR:3 COL:3 DEPTH:0 DEPR:0
# The members of a struct, and an inout parameter, which is an input as well.
numbers "$VP" 'struct S { float4 k : NAME; }; float4 main(S s) : POSITION { return 1; }' s.k input TEXCOORD:7
numbers "$FP" 'struct O { float4 k : NAME; }; O main() { O o; o.k = 1; return o; }' main.k output COLOR:3
numbers "$VP" 'void main(inout float4 a : NAME, out float4 q : POSITION) { q = a; }' a input TEXCOORD:7 COLOR:1
numbers "$FP" 'void main(inout float4 a : NAME) { a += 1; }' a input COLOR:1
# More digits than a number has, and small letters.
expect_number_refuse "$FP" 'float4 main(float4 p : TEXCOORD99999999999999999999) : COLOR { return p; }' \
    p TEXCOORD99999999999999999999 input 9
expect_number_refuse "$VP" 'float4 main(float4 p : texcoord8) : POSITION { return p; }' p texcoord8 input 7
# The number in brackets.  Digits before them belong to the name.
allowed "$FP" 'float4 main(float4 p : NAME) : COLOR { return p; }' 'TEXCOORD[9]'
expect_number_refuse "$FP" 'float4 main(float4 p : TEXCOORD[10]) : COLOR { return p; }' p 'TEXCOORD[10]' input 9
expect_number_refuse "$VP" 'void main(out float4 o : COLOR[2]) { o = 1; }' o 'COLOR[2]' output 1
expect_refuse "$FP" 'float4 main(float4 p : TEXCOORD1[2]) : COLOR { return p; }' p 'TEXCOORD1[2]' 'fp TEXCOORD1[2]'
# The message has the number as it was written.
expect_refuse "$FP" 'float4 main(float4 p : TEXCOORD1[0]) : COLOR { return p; }' p 'TEXCOORD1[0]' 'fp TEXCOORD1[0]'
expect_number_refuse "$VP" 'float4 main(float4 p : TEXCOORD[010]) : POSITION { return p; }' p 'TEXCOORD[010]' input 7
expect_number_refuse "$FP" 'float4 main(float4 p : COLOR[1000001]) : COLOR { return p; }' p 'COLOR[1000001]' input 1
# A uniform and a sampler keep such a number.
expect_accept "$FP" 'float4 main(uniform float4 u : TEXCOORD12) : COLOR { return u; }' 'fp uniform TEXCOORD12'
expect_accept "$VP" 'float4 main(float4 p : POSITION, uniform float4 u : COLOR7) : POSITION { return p * u; }' 'vp uniform COLOR7'
expect_accept "$FP" 'float4 main(float2 p : TEXCOORD0, sampler2D s : TEXCOORD12) : COLOR { return tex2D(s, p); }' 'fp sampler TEXCOORD12'

# The container has the register of an unused uniform as it was written.
expect_register() {
    printf 'uniform float4 u : register(%s); float4 main(float4 p : TEXCOORD0) : COLOR { return p; }' "$1" > "$work/case.cg"
    status="$(run "$FP" "$work/case.cg" "$work/case.bin")"
    [[ "$status" == 0 ]] || fail "fp unused register($1): exited $status"
    LC_ALL=C grep -qaP "\x00$1\x00" "$work/case.bin" || fail "fp unused register($1): not in the container"
}
expect_register C5
expect_register C1000001
# A register number with too many digits does not stop the compiler.
expect_accept "$FP" 'uniform float4 u : register(C99999999999); float4 main(float4 p : TEXCOORD0) : COLOR { return p; }' \
    'fp unused register(C99999999999)'

printf 'entry-unknown-semantic-test: PASS\n'
