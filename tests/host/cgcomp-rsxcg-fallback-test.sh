#!/usr/bin/env bash
# psl1ght patch 0028: cgcomp compiles with rsx-cg-compiler when the NVIDIA Cg
# runtime is missing (CGCOMP_RSXCG=1 forces that path) and writes PSL1GHT's
# rsxVertexProgram / rsxFragmentProgram layout.
#
# Rows (vertex and fragment shaders with a matrix, a texture and uniforms):
#   - the output has the right magic, counts and offsets, and the microcode is
#     the container's (16 bytes per instruction);
#   - vertex attributes: hardware attribute index and type for each input;
#   - a float4x4 uniform is one named constant entry per row (count 4);
#   - fragment: inputs at their TEX registers, the sampler as an attribute
#     at its texture unit, each uniform with a patch-offset table;
#   - rsx-cg-compiler missing: the old "Unable to load Cg" message, exit 1;
#   - a shader error: exit 1 and no output file.
#
# usage: cgcomp-rsxcg-fallback-test.sh [--cgcomp PATH] [--rsx-cg-compiler PATH]
#   Defaults: $PS3DEV/bin/cgcomp and $PS3DEV/bin/rsx-cg-compiler; skips without
#   them, or when that cgcomp predates 0028 (the red control: it ignores
#   CGCOMP_RSXCG).  Named tools never skip.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
cgcomp=""; rcg=""; named=0
while [ $# -gt 0 ]; do
    case $1 in
        --cgcomp) cgcomp=$2; named=1; shift 2 ;;
        --rsx-cg-compiler) rcg=$2; named=1; shift 2 ;;
        *) echo "usage: $0 [--cgcomp PATH] [--rsx-cg-compiler PATH]"; exit 2 ;;
    esac
done
pick() { [ -x "$1" ] && echo "$1" || { [ -x "$1.exe" ] && echo "$1.exe"; }; }
[ -n "$cgcomp" ] || cgcomp=$(pick "${PS3DEV:-/nonexistent}/bin/cgcomp")
[ -n "$rcg" ] || rcg=$(pick "${PS3DEV:-/nonexistent}/bin/rsx-cg-compiler")
if [ -z "$cgcomp" ] || [ -z "$rcg" ]; then
    [ $named -eq 1 ] && { echo "cgcomp-rsxcg-fallback: tool missing"; exit 2; }
    echo "SKIP: cgcomp-rsxcg-fallback-test (no PS3DEV cgcomp / rsx-cg-compiler)"; exit 0
fi
command -v python3 > /dev/null || { echo "SKIP: cgcomp-rsxcg-fallback-test (no python3)"; exit 0; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/t.vcg" <<'EOF'
void main(float3 pos : POSITION, float3 nrm : NORMAL, float2 uv : TEXCOORD0,
          uniform float4x4 mvp, uniform float4 tint,
          out float4 oPos : POSITION, out float3 oN : TEXCOORD0, out float2 oUv : TEXCOORD1)
{
    oPos = mul(mvp, float4(pos, 1.0f)) * tint;
    oN = nrm;
    oUv = uv;
}
EOF
cat > "$work/t.fcg" <<'EOF'
void main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1, uniform float3 light,
          uniform float shine, uniform sampler2D tex, out float4 c : COLOR)
{
    c = tex2D(tex, uv) * max(dot(normalize(n), light), 0.0f) * shine;
}
EOF
printf 'void main(out float4 c : COLOR) { c = undefined_thing; }\n' > "$work/bad.fcg"

export CGCOMP_RSXCG=1 RSX_CG_COMPILER="$rcg"
"$cgcomp" -v "$work/t.vcg" "$work/t.vpo" > "$work/v.log" 2>&1; vrc=$?
"$cgcomp" -f "$work/t.fcg" "$work/t.fpo" > "$work/f.log" 2>&1; frc=$?
if [ $named -eq 0 ] && ! grep -q 'compiling .* with rsx-cg-compiler' "$work/v.log"; then
    echo "SKIP: cgcomp-rsxcg-fallback-test (cgcomp without 0028; it is the red control)"; exit 0
fi
status=0
ok() { echo "cgcomp-rsxcg-fallback: ok   $*"; }
bad() { echo "cgcomp-rsxcg-fallback: FAIL $*"; status=1; }
[ $vrc -eq 0 ] && [ $frc -eq 0 ] && ok "vertex and fragment compile (rc $vrc/$frc)" || bad "compile rc $vrc/$frc: $(tail -2 "$work/v.log" "$work/f.log" | tr '\n' ' ')"

python3 - "$work/t.vpo" "$work/t.fpo" > "$work/check.log" 2>&1 <<'EOF' || status=1
import struct, sys
fails = []
def check(c, what):
    print(('ok   ' if c else 'FAIL ') + what)
    if not c: fails.append(what)
def load(p):
    d = open(p, 'rb').read()
    magic, _, regs, nattr, nconst, ninsn, aoff, coff, uoff = struct.unpack_from('>6H3I', d, 0)
    def name(o): return d[o:d.index(b'\0', o)].decode() if o else ''
    attrs = [(name(struct.unpack_from('>I', d, aoff + 12 * i)[0]),) + struct.unpack_from('>IB', d, aoff + 12 * i + 4) for i in range(nattr)]
    consts = [(name(struct.unpack_from('>I', d, coff + 28 * i)[0]),) + struct.unpack_from('>IBBB', d, coff + 28 * i + 4) for i in range(nconst)]
    return d, magic, regs, ninsn, uoff, attrs, consts
d, magic, regs, ninsn, uoff, attrs, consts = load(sys.argv[1])
check(magic == 0x5650, 'vertex magic VP')
check(ninsn > 0 and uoff % 16 == 0 and len(d) == uoff + 16 * ninsn, 'vertex microcode: %d instructions at a 16-byte offset, file ends with it' % ninsn)
check(sorted((a[0], a[1], a[2]) for a in attrs) == [('nrm', 2, 8), ('pos', 0, 8), ('uv', 8, 7)], 'vertex attributes (name, index, type): %s' % attrs)
mvp = [c for c in consts if c[0] == 'mvp']
check(len(mvp) == 1 and mvp[0][2] == 11 and mvp[0][4] == 4, 'float4x4 mvp: one named entry, type 11, count 4')
i = consts.index(mvp[0]) if mvp else 0
check(mvp and [c[1] for c in consts[i:i + 4]] == [mvp[0][1] + r for r in range(4)] and all(c[0] == '' for c in consts[i + 1:i + 4]), 'mvp rows: consecutive indices, unnamed rows 1-3')
check(any(c[0] == 'tint' and c[2] == 9 for c in consts), 'float4 tint constant')
d, magic, regs, ninsn, uoff, attrs, consts = load(sys.argv[2])
check(magic == 0x4650, 'fragment magic FP')
check(ninsn > 0 and len(d) == uoff + 16 * ninsn, 'fragment microcode: %d instructions, file ends with it' % ninsn)
check(sorted((a[0], a[1], a[2]) for a in attrs) == [('n', 4, 8), ('tex', 0, 15), ('uv', 5, 7)], 'fragment attributes (TEX0 4, TEX1 5, sampler at unit 0): %s' % attrs)
for nm in ('light', 'shine'):
    c = [x for x in consts if x[0] == nm]
    ok = len(c) == 1
    if ok:
        n = struct.unpack_from('>I', d, c[0][1])[0]
        offs = struct.unpack_from('>%dI' % n, d, c[0][1] + 4)
        ok = n > 0 and all(o % 16 == 0 and o < 16 * ninsn for o in offs)
    check(ok, 'uniform %s: patch table with in-range 16-byte offsets' % nm)
sys.exit(1 if fails else 0)
EOF
sed 's/^/cgcomp-rsxcg-fallback: /' "$work/check.log"

RSX_CG_COMPILER=/nonexistent/rsx-cg-compiler "$cgcomp" -v "$work/t.vcg" "$work/x.vpo" > "$work/miss.log" 2>&1; mrc=$?
[ $mrc -eq 1 ] && grep -q 'Unable to load Cg' "$work/miss.log" && ok "rsx-cg-compiler missing: 'Unable to load Cg', exit 1" || bad "rsx-cg-compiler missing: rc $mrc"
"$cgcomp" -f "$work/bad.fcg" "$work/bad.fpo" > "$work/bad.log" 2>&1; brc=$?
[ $brc -eq 1 ] && [ ! -e "$work/bad.fpo" ] && ok "shader error: exit 1, no output" || bad "shader error: rc $brc, output $([ -e "$work/bad.fpo" ] && echo present || echo absent)"

[ $status -eq 0 ] && echo "cgcomp-rsxcg-fallback-test: PASS" || echo "cgcomp-rsxcg-fallback-test: FAIL"
exit $status
