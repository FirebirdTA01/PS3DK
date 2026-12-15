#!/usr/bin/env bash
# #pragma texformat must be diagnosed, not silently ignored.
#
# The established compiler accepts #pragma texformat; this compiler does not
# implement it.  The preprocessor now prints one warning naming the pragma and
# passes the directive through, so the emitted container is unchanged.  This
# guard checks: the warning appears exactly once for a shader that uses the
# pragma, does not appear for one that does not, the container is byte-identical
# either way, and a pragma hidden inside #if 0 produces no warning.
set -euo pipefail

compiler="${1:?compiler required}"
[[ -x "$compiler" ]] || { printf 'FAIL: compiler not executable: %s\n' "$compiler" >&2; exit 1; }

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

# A: uses #pragma texformat on line 1.
cat > "$work/A.cg" <<'EOF'
#pragma texformat s RGBA8
uniform sampler2D s;
float4 main(float2 t : TEXCOORD0) : COLOR { return tex2D(s, t); }
EOF

# B: the same shader without the pragma line.
cat > "$work/B.cg" <<'EOF'
uniform sampler2D s;
float4 main(float2 t : TEXCOORD0) : COLOR { return tex2D(s, t); }
EOF

# C: the pragma inside #if 0 ... #endif.
cat > "$work/C.cg" <<'EOF'
#if 0
#pragma texformat s RGBA8
#endif
uniform sampler2D s;
float4 main(float2 t : TEXCOORD0) : COLOR { return tex2D(s, t); }
EOF

compile() { # <src> <out.fpo> <stderr-file>
    "$compiler" -p sce_fp_rsx --emit-container "$2" "$1" >"$2.stdout" 2>"$3"
}

# (a) A exits 0.
compile "$work/A.cg" "$work/A.fpo" "$work/A.err" || fail "A exited non-zero"
rc_a=$?
[[ $rc_a -eq 0 ]] || fail "A exit code $rc_a, expected 0"

# (b) A's stderr contains the warning exactly once.
n=$(grep -cF 'warning: #pragma texformat is not supported and has no effect' "$work/A.err" || true)
[[ $n -eq 1 ]] || fail "A stderr has $n texformat warnings, expected exactly 1"

# (c) B exits 0 and its stderr does NOT contain 'texformat'.
compile "$work/B.cg" "$work/B.fpo" "$work/B.err" || fail "B exited non-zero"
rc_b=$?
[[ $rc_b -eq 0 ]] || fail "B exit code $rc_b, expected 0"
if grep -qF 'texformat' "$work/B.err"; then
    fail "B stderr mentions texformat but B has no pragma"
fi

# (d) A.fpo and B.fpo are byte-identical.
cmp -s "$work/A.fpo" "$work/B.fpo" || fail "A.fpo and B.fpo differ"

# (e) C (pragma inside #if 0) gives no texformat warning.
compile "$work/C.cg" "$work/C.fpo" "$work/C.err" || fail "C exited non-zero"
rc_c=$?
[[ $rc_c -eq 0 ]] || fail "C exit code $rc_c, expected 0"
if grep -qF 'texformat' "$work/C.err"; then
    fail "C stderr mentions texformat but the pragma is inside #if 0"
fi

printf 'pragma-texformat-warning-test: PASS\n'
exit 0
