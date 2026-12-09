"""Mutation sweep: for every FP container a wired checker reads, flip the
first R0 write to NVFX_COND_FL and require the checker's own guard to
reject it BY REASON.

The review method: a mutant that escapes means a container the checker
judges never reaches its guard - the hollow shape this audit is about.
Escaped must be 0 per checker.

PER-BRANCH COVERAGE: each branch's sweep covers exactly the checkers wired
on that branch, so every branch passes on its own.  The sets:

  #394 (tests/shader-predication-guards):
      dead-texture, mrt_output, entry_sampler, generic_sampler,
      entry_array_value, nested_struct,
      shell rows: computed-lane-insert, direct-sqrt, dot-width,
      depth-export, divr-opcode, half-precision, insert-lane-of-vector,
      fp-sources

  #395 (tests/shader-predication-guards-2):
      #394's set, plus
      pow_constant, sampler_array, sampler_binding, struct_field_update

  #396 (tests/shader-predication-guards-3):
      #394's set, plus
      tex1d, vecinsert

Usage: python3 mutation-sweep.py <name|all> [<compiler>]
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
SHADERS = REPO / 'tools/rsx-cg-compiler/tests/shaders'
sys.path.insert(0, str(HERE))
import predication_check  # noqa: E402

COMPILER = sys.argv[2] if len(sys.argv) > 2 else os.environ.get(
    'RSX_CG_COMPILER', '/tmp/rsxbuild/rsx-cg-compiler')
NAME = sys.argv[1] if len(sys.argv) > 1 else 'all'


def flip_first_r0(blob):
    """Return the blob with the first R0-writing instruction's condition test
    flipped to NVFX_COND_FL, or None if there is no R0 write to flip."""
    try:
        mutant, index = predication_check.mutate(blob)
        return mutant, index
    except SystemExit:
        return None


def sweep(label, containers, expect_predicated_by_design=(), expect_no_r0_write=()):
    """containers: list of (name, blob).  Each container's first R0 write is
    flipped; the checker's guard must reject the mutant BY REASON.  Containers
    in expect_predicated_by_design must ALREADY be predicated (stale-exclusion
    proof); containers in expect_no_r0_write must have no R0 write at all."""
    caught = escaped = skipped = rejected_by_design = 0
    for name, blob in containers:
        if name in expect_no_r0_write:
            mutant = flip_first_r0(blob)
            if mutant is None:
                skipped += 1
            else:
                print(f'  {label}/{name}: claimed no R0 write but a mutant was produced')
                escaped += 1
            continue
        if name in expect_predicated_by_design:
            found = predication_check.problems(blob)
            if found:
                rejected_by_design += 1
            else:
                print(f'  {label}/{name}: STALE EXCLUSION - listed predicated-by-design but clean')
                escaped += 1
            continue
        mutant = flip_first_r0(blob)
        if mutant is None:
            skipped += 1
            continue
        found = predication_check.problems(mutant[0])
        expected = 'instruction %d has condition test 0 (not TR): a predicated write' % mutant[1]
        if expected in found and len(found) == 1:
            caught += 1
        else:
            print(f'  {label}/{name}: ESCAPED - flip produced {found!r}')
            escaped += 1
    print(f'{label}: caught={caught} escaped={escaped} skipped(no R0 write)={skipped} '
          f'predicated-by-design-verified={rejected_by_design}')
    return escaped


def compile_fp(src_text, tag, work, profile='sce_fp_rsx'):
    src = work / (tag + '.cg')
    out = work / (tag + '.fpo')
    src.write_text(src_text)
    r = subprocess.run([COMPILER, '-p', profile, '--emit-container', str(out), str(src)],
                       capture_output=True, timeout=30)
    if r.returncode != 0:
        return None
    return out.read_bytes()


def compile_cg_file(path, tag, work, profile='sce_fp_rsx'):
    out = work / (tag + '.fpo')
    r = subprocess.run([COMPILER, '-p', profile, '--emit-container', str(out), str(path)],
                       capture_output=True, timeout=30)
    if r.returncode != 0:
        return None
    return out.read_bytes()


def compile_corpus(work):
    """The fp-sources-test.sh corpus walk: every fragment-shader source the
    tree ships, compiled the same way."""
    containers = []
    for src in sorted(SHADERS.glob('*.cg')) + sorted(SHADERS.glob('*.fcg')):
        if src.name.endswith('_v.cg') or src.name.endswith('.vcg'):
            continue
        blob = compile_cg_file(src, 'corpus_' + src.stem, work)
        if blob is not None:
            containers.append((src.name, blob))
    return containers


# FP exclusion list from fp-sources-test.sh, verbatim: these fixtures are
# predicated BY DESIGN.  The sweep verifies each is ACTUALLY predicated.
FP_PREDICATED_BY_DESIGN = {
    'fp_any_reduction_f.cg', 'fp_any_reduction_twin_f.cg',
    'fp_atan2_lanes_f.cg', 'fp_atan2_scalar_f.cg', 'fp_atan2_swizzle_f.cg',
    'fp_atan_lanes_f.cg', 'fp_atan_scalar_f.cg', 'fp_atan_swizzle_f.cg',
    'fp_cf_diamond_f.cg', 'fp_cf_early_return_f.cg', 'fp_cf_early_return_tail_shared_expr_f.cg',
    'fp_cf_guarded_divide_f.cg', 'fp_cf_nested_diamond_f.cg',
    'fp_cmp_two_varyings_f.cg', 'fp_cmp_uniform_literal_f.cg',
    'fp_comma_ternary_ctl_f.cg', 'fp_comma_ternary_f.cg',
    'fp_composed_full_mask_f.cg', 'fp_cross_block_source_lanes_f.cg',
    'fp_discard_and_f.cg', 'fp_discard_else_f.cg', 'fp_discard_ge_f.cg',
    'fp_discard_ge_rev_f.cg', 'fp_discard_lt_f.cg', 'fp_discard_merge_f.cg',
    'fp_discard_nested_f.cg', 'fp_discard_not_f.cg', 'fp_discard_ops_f.cg',
    'fp_discard_or_f.cg', 'fp_discard_then_work_f.cg', 'fp_discard_two_f.cg',
    'fp_discard_uncond_f.cg',
    'fp_distance2_stale_z_f.cg', 'fp_distance4_width_f.cg',
    'fp_empty_dead_fetch_f.cg', 'fp_empty_deadcode_f.cg', 'fp_empty_discard_only_f.cg',
    'fp_empty_entry_f.cg', 'fp_empty_unused_input_f.cg',
    'fp_faceforward1_f.cg', 'fp_faceforward2_f.cg', 'fp_faceforward3_f.cg',
    'fp_faceforward4_f.cg', 'fp_faceforward_lane_f.cg', 'fp_faceforward_zero_f.cg',
    'fp_fog_after_kill_f.cg', 'fp_fog_distinct_inputs_f.cg',
    'fp_ftoi_itof_lanes_f.cg', 'fp_ftoi_itof_swizzle_f.cg',
    'fp_global_array_if_f.cg', 'fp_global_two_arrays_if_f.cg',
    'fp_half_output_merged_return_f.cg', 'fp_implicit_condition_if_f.cg',
    'fp_inline_if_else_f.cg', 'fp_inline_if_f.cg', 'fp_inline_return_in_if_f.cg',
    'fp_join_order_decl_f.cg', 'fp_join_order_decl_swapped_f.cg',
    'fp_join_order_renamed_f.cg', 'fp_join_order_shared_prevalue_f.cg',
    'fp_local_array_if_f.cg', 'fp_normalized_phong_vecinsert_f.cg',
    'fp_output_stored_thrice_f.cg', 'fp_overload_widen_f.cg',
    'fp_overload_widen_half_f.cg', 'fp_overload_widen_half_twin_f.cg',
    'fp_overload_widen_near_f.cg', 'fp_overload_widen_rev_near_f.cg',
    'fp_overload_widen_twin_f.cg', 'fp_pow_computed_literal_f.cg',
    'fp_select_merge_inputs_f.cg', 'fp_selpred_output_alias_f.cg',
    'fp_selpred_reuse_alias_f.cg', 'fp_selpred_scalar_assignment_f.cg',
    'fp_selpred_shared_scalar_f.cg', 'fp_short_circuit_precomputed_sqrt_f.cg',
    'fp_short_circuit_shared_sqrt_f.cg', 'fp_short_circuit_sqrt_refuse_f.cg',
    'fp_short_rsqrt_and_f.cg', 'fp_short_sqrt_and_f.cg', 'fp_short_sqrt_discard_f.cg',
    'fp_short_sqrt_or_f.cg', 'fp_short_sqrt_zero_f.cg', 'fp_short_tree_not_f.cg',
    'fp_short_tree_or_f.cg', 'fp_static_const_infinity_f.cg',
    'fp_struct_return_branch_control_f.cg', 'fp_struct_return_branch_f.cg',
    'fp_txp_shadow_f.cg', 'fp_vecinsert_select_specular_f.cg',
}


def sweep_dead_texture():
    # dead-texture-check.py's compile_body fixture set (its PREDICATED_BY_DESIGN
    # is texture_kill only).
    cases = [
        ('unused', 'float4 dead=tex2D(b,p.xy);return tex2D(a,p.xy);'),
        ('overwritten', 'float4 c=tex2D(b,p.xy)*2;c=tex2D(a,p.xy);return c;'),
        ('projective', 'float4 dead=tex2Dproj(b,p);return tex2D(a,p.xy);'),
        ('transitive', 'float4 dead=tex2D(b,tex2D(a,p.xy).xy);return p;'),
        ('two_live', 'return tex2D(a,p.xy)+tex2D(b,p.zw);'),
        ('texture_kill', 'if(tex2D(b,p.xy).x<0.5)discard;return tex2D(a,p.xy);'),
        ('alpha_kill', '\n#pragma alphakill b\nfloat4 dead=tex2D(b,p.xy);return tex2D(a,p.xy);'),
        ('upper_alpha_kill', '\n#pragma ALPHAKILL b\nfloat4 dead=tex2D(b,p.xy);return tex2D(a,p.xy);'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, body in cases:
            blob = compile_fp('float4 main(float4 p:TEXCOORD0,uniform sampler2D a,uniform sampler2D b):COLOR{' + body + '}', name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('dead-texture', containers, expect_predicated_by_design={'texture_kill'})


def sweep_mrt():
    # mrt_output_check.py's check() and check_arithmetic() fixture set.
    cases = [
        ('float-single-0', 'void main(float4 p:TEXCOORD0, out float4 o:COLOR0) { o=p; }'),
        ('half-single-0', 'void main(float4 p:TEXCOORD0, out half4 o:COLOR0) { o=p; }'),
        ('float-four', 'void main(float4 p:TEXCOORD0, out float4 o0:COLOR0, out float4 o1:COLOR1, out float4 o2:COLOR2, out float4 o3:COLOR3) { o0=p; o1=p.wzyx; o2=p.yzwx; o3=p.zwxy; }'),
        ('mul-half', 'void main(float4 p:TEXCOORD0,out half4 a:COLOR0,out float4 b:COLOR1) { a=p*1.003; b=p; }'),
        ('add-float', 'void main(float4 p:TEXCOORD0,out half4 a:COLOR0,out float4 b:COLOR1) { a=p+p.wzyx; b=p; }'),
        ('scalar-broadcast', 'void main(float4 p:TEXCOORD0, out float4 o:COLOR2) { o=p.z; }'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, body in cases:
            blob = compile_fp(body, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('mrt_output', containers)


def sweep_entry_sampler():
    # entry_sampler_check.py's FP accept rows (the CASES list, stage fp).
    # The checker substitutes the Qsampler template with each spelling; the
    # sweep uses the uniform spelling, which is what the guard judges.
    cases = [
        ('sample_1D', 'float4 main(float4 p:TEXCOORD0,uniform sampler1D s):COLOR{return tex1D(s,p.x);}'),
        ('sample_2D', 'float4 main(float4 p:TEXCOORD0,uniform sampler2D s):COLOR{return tex2D(s,p.xy);}'),
        ('sample_3D', 'float4 main(float4 p:TEXCOORD0,uniform sampler3D s):COLOR{return tex3D(s,p.xyz);}'),
        ('sample_CUBE', 'float4 main(float4 p:TEXCOORD0,uniform samplerCUBE s):COLOR{return texCUBE(s,p.xyz);}'),
        ('implicit_varying', 'void main(uniform sampler2D s,float2 uv,out float4 colour){colour=tex2D(s,uv);}'),
        ('explicit_registers', 'float4 main(float4 p:TEXCOORD0,uniform sampler2D a:register(s3),uniform sampler2D b:register(s1)):COLOR{return tex2D(a,p.xy)*0.25+tex2D(b,p.zw)*0.75;}'),
        ('unused_inputs', 'void main(uniform sampler2D unused,uniform sampler2D live,float2 dead,float2 uv,out float4 colour){colour=tex2D(live,uv);}'),
        ('helper_argument', 'float4 fetch(in sampler2D s,float2 uv){return tex2D(s,uv);}\nfloat4 main(float2 uv:TEXCOORD0,uniform sampler2D s:TEXUNIT3):COLOR{return fetch(s,uv);}'),
        ('fragment_lod', 'float4 main(float4 uv:TEXCOORD0,uniform sampler2D s:TEXUNIT2):COLOR{return tex2Dlod(s,uv);}'),
        ('const_input', 'float4 main(float2 uv:TEXCOORD0,uniform sampler2D s):COLOR{return tex2D(s,uv);}'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, source in cases:
            blob = compile_fp(source, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('entry_sampler', containers)


def sweep_generic_sampler():
    # generic_sampler_check.py's FP CASES (the add() calls with stage fp and
    # the distinct_overload rows).
    cases = [
        ('entry_two_units', 'float4 main(float2 uv:TEXCOORD0,uniform sampler a:register(s0),uniform sampler b:register(s1)):COLOR{return tex2D(a,uv)*0.25+tex2D(b,uv)*0.75;}'),
        ('global_two_units', 'sampler a:register(s1); sampler b:register(s3); float4 main(float2 uv:TEXCOORD0):COLOR{return tex2D(a,uv)+tex2D(b,uv)*0.5;}'),
        ('horizontal_samples', 'sampler s:register(s2); float4 main(float2 uv:TEXCOORD0):COLOR{return tex2D(s,uv)*0.5+tex2D(s,uv+float2(0.125,0))*0.25+tex2D(s,uv-float2(0.125,0))*0.25;}'),
        ('vertical_samples', 'sampler s:register(s2); float4 main(float2 uv:TEXCOORD0):COLOR{return tex2D(s,uv)*0.5+tex2D(s,uv+float2(0,0.25))*0.25+tex2D(s,uv-float2(0,0.25))*0.25;}'),
        ('entry_colour_transform', 'float4 main(float2 uv:TEXCOORD0,uniform sampler s:register(s2)):COLOR{return saturate(tex2D(s,uv)-float4(0.1,0.2,0.3,0.4));}'),
        ('entry_none', 'void main(sampler s:register(s2),float2 uv,out float4 colour){colour=tex2D(s,uv);}'),
        ('entry_in', 'void main(in sampler s:register(s2),float2 uv,out float4 colour){colour=tex2D(s,uv);}'),
        ('entry_uniform', 'void main(uniform sampler s:register(s2),float2 uv,out float4 colour){colour=tex2D(s,uv);}'),
        ('unused_entry', 'float4 main(uniform sampler s:register(s2),float4 uv:TEXCOORD0):COLOR{return uv;}'),
        ('helper_generic_to_generic', 'float4 fetch(sampler t,float2 uv){return tex2D(t,uv);}\nsampler s:register(s2); float4 main(float2 uv:TEXCOORD0):COLOR{return fetch(s,uv);}'),
        ('helper_generic_to_2D', 'float4 fetch(sampler2D t,float2 uv){return tex2D(t,uv);}\nsampler s:register(s2); float4 main(float2 uv:TEXCOORD0):COLOR{return fetch(s,uv);}'),
        ('helper_2D_to_generic', 'float4 fetch(sampler t,float2 uv){return tex2D(t,uv);}\nsampler2D s:register(s2); float4 main(float2 uv:TEXCOORD0):COLOR{return fetch(s,uv);}'),
        ('fragment_lod', 'sampler s:register(s2); float4 main(float4 uv:TEXCOORD0):COLOR{return tex2Dlod(s,uv.wzyx);}'),
        ('fragment_bias', 'sampler s:register(s2); float4 main(float4 uv:TEXCOORD0):COLOR{return tex2Dbias(s,uv.wzyx);}'),
        ('fragment_projected', 'sampler s:register(s2); float4 main(float4 uv:TEXCOORD0):COLOR{return tex2Dproj(s,uv.wzyx);}'),
        ('distinct_overload_generic', 'float4 fetch(sampler s){return float4(1,2,3,4);}\nfloat4 fetch(sampler2D s){return float4(5,6,7,8);}\nsampler s:register(s2); float4 main(float4 p:TEXCOORD0):COLOR{return fetch(s);}'),
        ('distinct_overload_typed', 'float4 fetch(sampler s){return float4(1,2,3,4);}\nfloat4 fetch(sampler2D s){return float4(5,6,7,8);}\nsampler2D s:register(s2); float4 main(float4 p:TEXCOORD0):COLOR{return fetch(s);}'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, source in cases:
            blob = compile_fp(source, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('generic_sampler', containers)


def sweep_entry_array_value():
    # entry_array_value_check.py's FP accept rows (from the cases JSON).
    import json
    rows = json.loads((HERE / 'entry_array_value_cases.json').read_text())
    containers = []
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for row in rows:
            if row['profile'] != 'sce_fp_rsx' or row.get('refusal'):
                continue
            blob = compile_fp(row['source'], row['name'], work)
            if blob is not None:
                containers.append((row['name'], blob))
    return sweep('entry_array_value', containers)


def sweep_nested_struct():
    # nested_struct_check.py's FP fixtures (the check_fp_predication calls).
    cases = [
        ('a4_nested', 'struct I { float4 v; };\nstruct R { float4 p : COLOR; I i; };\nR main(float4 t : TEXCOORD0) { R r; r.i.v.xy = t.xy; r.i.v.zw = t.zw; r.p = r.i.v; return r; }'),
        ('whole_write', 'struct I { float4 v; };\nstruct R { float4 p : COLOR; I i; };\nR main(float4 t : TEXCOORD0) { R r; r.i.v = t; r.p = r.i.v; return r; }'),
        ('deep_nested', 'struct A { float4 v; };\nstruct B { A a; };\nstruct C { float4 p : COLOR; B b; };\nC main(float4 t : TEXCOORD0) { C c; c.b.a.v = t; c.p = c.b.a.v; return c; }'),
        ('siblings', 'struct I { float4 v; };\nstruct R { float4 p : COLOR; I i; };\nR main(float4 t : TEXCOORD0) { R r1; R r2; r1.i.v = t; r2.i.v = t.wzyx; r1.p = r1.i.v + r2.i.v; return r1; }'),
        ('untouched', 'struct I { float4 v; float4 untouched_leaf; };\nstruct R { float4 p : COLOR; float4 unwritten_out : TEXCOORD1; I i; };\nR main(float4 t : TEXCOORD0) { R r; r.i.v = t; r.p = r.i.v; return r; }'),
        ('nested_fp_export', 'struct I { float4 v : COLOR; };\nstruct R { I i; float4 keep : COLOR1; };\nR main(float4 t : TEXCOORD0) { R r; r.i.v.xy = t.xy; r.i.v.zw = t.zw; r.keep = t; return r; }'),
        ('both_nested_unwritten_float', 'struct I { half4 c : COLOR; float4 unused : COLOR1; };\nstruct R { I i; };\nR main(float4 t : TEXCOORD0) { R r; r.i.c = t; return r; }'),
        ('nested_half', 'struct I { half4 c : COLOR; };\nstruct R { I i; };\nR main(float4 t : TEXCOORD0) { R r; r.i.c = t; return r; }'),
        ('nested_unwritten_float', 'struct I { float4 c : COLOR; };\nstruct R { I i; };\nR main(float4 t : TEXCOORD0) { R r; r.i.c = t; return r; }'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, source in cases:
            blob = compile_fp(source, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('nested_struct', containers)


def sweep_shell_row(name, source_path):
    """One shell row: compile its fixture source and sweep the container."""
    src = SHADERS / source_path
    if not src.exists():
        print(f'{name}: fixture missing: {source_path}')
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        blob = compile_cg_file(src, name, work)
    if blob is None:
        print(f'{name}: compile failed')
        return 1
    return sweep(name, [(name, blob)])


def sweep_fp_sources():
    # fp-sources-test.sh's corpus walk: every fragment source the tree ships.
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = compile_corpus(work)
    if not containers:
        print('fp-sources: no corpus containers compiled - the walk broke')
        return 1
    return sweep('fp-sources', containers,
                 expect_predicated_by_design=FP_PREDICATED_BY_DESIGN)


def sweep_pow():
    # pow_constant_check.py's value + shape fixtures (the FP ones).
    cases = [
        ('fp_pow_int_exponents_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(p, p);}', None),
        ('fp_pow_zero_exponent_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(p, 0.0);}', None),
        ('fp_pow_vec_two_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(p, 2.0);}', None),
        ('fp_pow_roots_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(p, 0.5);}', None),
        ('fp_pow_scaled_four_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(p, 4.0);}', None),
        ('fp_pow_nested_strand_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(1.0 - p*p, 2.0);}', None),
        ('fp_pow_uniform_exponent_f', 'float4 main(float4 p:TEXCOORD0):COLOR{return pow(p, 2.5);}', None),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, body, _ in cases:
            blob = compile_fp(body, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('pow_constant', containers)


def sweep_sampler_array():
    # sampler_array_check.py's FP rows (the cases() list, sce_fp_rsx).
    cases = []
    for scope in ('entry', 'global'):
        definitions = [
            ('ordered', 'tex2D(a[0],p)+tex2D(a[1],q)'),
            ('reverse', 'tex2D(a[1],p)+tex2D(a[0],q)'),
            ('sparse', 'tex2D(a[0],p)+tex2D(a[2],q)'),
            ('trailing', 'tex2D(a[0],p)'),
            ('repeated', 'tex2D(a[1],p)+tex2D(a[1],q)'),
            ('helper', 'sampleOne(a[1],p)+sampleOne(a[0],q)'),
        ]
        prefix = ('float4 sampleOne(sampler2D s,float2 uv){return tex2D(s,uv);}\n'
                  if scope else '')
        for name, expr in definitions:
            decl = 'uniform sampler2D a[3];\n' if scope == 'global' else ''
            param = '' if scope == 'global' else ',uniform sampler2D a[3]'
            cases.append((scope + '-' + name,
                          prefix + 'float4 main(float2 p:TEXCOORD0,float2 q:TEXCOORD1' + param + '):COLOR{' + decl + 'return ' + expr + ';}'))
        cases.append((scope + '-sixteen',
                      prefix + 'float4 main(float2 p:TEXCOORD0,float2 q:TEXCOORD1' + ('' if scope == 'global' else ',uniform sampler2D a[16]') + '):COLOR{' + ('uniform sampler2D a[16];\n' if scope == 'global' else '') + 'return ' + '+'.join('tex2D(a[%d],p)' % i for i in range(16)) + ';}'))
    cases.append(('scalar-control', 'float4 main(float2 p:TEXCOORD0,uniform sampler2D a:TEXUNIT3):COLOR{return tex2D(a,p);}'))
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, source in cases:
            blob = compile_fp(source, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('sampler_array', containers)


def sweep_sampler_binding():
    # sampler_binding_check.py's FP rows.
    cases = []
    for kind, fn, coord in [('2D', 'tex2D', 'p.xy'), ('1D', 'tex1D', 'p.xy'),
                            ('CUBE', 'texCUBE', 'p.xyz'), ('RECT', 'texRECT', 'p.xy')]:
        for binding in ('TEXUNIT3', 'register(s3)'):
            for location in ('entry', 'global'):
                decl = 'uniform sampler' + kind + ' s:' + binding + ';'
                header = decl if location == 'global' else ''
                param = ',' + decl if location == 'entry' else ''
                cases.append((kind + '_' + binding + '_' + location,
                              header + 'float4 main(float4 p:TEXCOORD0' + param + '):COLOR{return ' + fn + '(s,' + coord + ');}'))
    cases += [
        ('reserve_explicit', 'float4 main(float2 p:TEXCOORD0,float2 q:TEXCOORD1,uniform sampler2D a,uniform sampler2D b:TEXUNIT0):COLOR{return tex2D(a,p)+tex2D(b,q);}'),
        ('cross_scope', 'uniform sampler2D b:TEXUNIT0;float4 main(float2 p:TEXCOORD0,float2 q:TEXCOORD1,uniform sampler2D a):COLOR{return tex2D(a,p)+tex2D(b,q);}'),
        ('same_unit', 'float4 main(float2 p:TEXCOORD0,float2 q:TEXCOORD1,uniform sampler2D a:TEXUNIT3,uniform sampler2D b:TEXUNIT3):COLOR{return tex2D(a,p)+tex2D(b,q);}'),
        ('mixed_same_unit', 'float4 main(float4 p:TEXCOORD0,float4 q:TEXCOORD1,uniform sampler1D a:TEXUNIT3,uniform sampler2D b:TEXUNIT3):COLOR{return tex1D(a,p.wz)+tex2D(b,q.zw);}'),
        ('unit15', 'float4 main(float2 p:TEXCOORD0,uniform sampler2D s:TEXUNIT15):COLOR{return tex2D(s,p);}'),
        ('unused_invalid', 'float4 main(float2 p:TEXCOORD0,uniform sampler2D s:TEXUNIT16):COLOR{return float4(p,0,1);}'),
        ('dead_binding', 'float4 main(float2 p:TEXCOORD0,uniform sampler2D a:TEXUNIT0,uniform sampler2D b):COLOR{float4 dead=tex2D(a,p);return tex2D(b,p);}'),
        ('alpha_binding', '#pragma alphakill a\nfloat4 main(float2 p:TEXCOORD0,uniform sampler2D a:TEXUNIT0,uniform sampler2D b):COLOR{float4 dead=tex2D(a,p);return tex2D(b,p);}'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, source in cases:
            blob = compile_fp(source, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('sampler_binding', containers)


def sweep_struct_field_update():
    # struct_field_update_check.py's fixture set.
    cases = {
        'rgb': 'V.rgb = p.zyx * 0.25;',
        'alpha': 'V.a = p.z * 0.25;',
        'permuted': 'V.zy = p.wx;',
        'compound': 'V.rgb *= p.zyx;',
        'self_read': 'V.rgb = V.bgr * p.xyz;',
        'repeated': 'V.xyz = p.zyx; V.y = p.w;',
        'scalar_broadcast': 'V.rgb = p.z;',
        'overwrite': 'V.rgb = p.zyx; V = p.wzyx;',
    }
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, body in cases.items():
            struct = ('struct Result { float4 color : COLOR; }; '
                      'Result main(float4 p : TEXCOORD0) { Result r; r.color=p; '
                      + body.replace('V', 'r.color') + ' return r; }')
            blob = compile_fp(struct, name, work)
            if blob is not None:
                containers.append((name, blob))
        for label, statement in [('scalar_result', 'float a=(r.color.w=p.z); return a;'),
                                 ('vector_result', 'float3 a=(r.color.zyx=p.xyz); return float4(a,p.w);')]:
            blob = compile_fp('struct R { float4 color; }; float4 main(float4 p:TEXCOORD0):COLOR { R r; r.color=p; '
                              + statement + ' }', label, work)
            if blob is not None:
                containers.append((label, blob))
        return sweep('struct_field_update', containers)


def sweep_tex1d():
    # tex1d_check.py's fixture set: the checkers read every compiled container
    # in its loops.  The guard is now in the loader, so the sweep exercises the
    # same fixture sources the checker compiles.
    cases = [
        ('scalar', 'float4 main(float4 p:TEXCOORD0,uniform sampler1D s):COLOR{return tex1D(s,p.x);}', None),
        ('vector2', 'float4 main(float4 p:TEXCOORD0,uniform sampler1D s):COLOR{return tex1D(s,p.xy);}', None),
        ('computed', 'float4 main(float4 p:TEXCOORD0,uniform sampler1D s):COLOR{return tex1D(s,p.zy);}', None),
        ('unused_binding', 'float4 main(float4 p:TEXCOORD0,uniform sampler1D s,uniform sampler1D t):COLOR{return tex1D(s,p.x);}', None),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, body, _ in cases:
            blob = compile_fp(body, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('tex1d', containers)


def sweep_vecinsert():
    # vecinsert_chain_check.py's FP fixture set.
    cases = [
        ('xyz_w', 'struct R {float4 p:COLOR;}; R main(float4 t:TEXCOORD0){R r;r.p.xyz=t.xyz; r.p.w=1;return r;}'),
        ('loop', 'struct R {float4 p:COLOR;}; R main(float4 t:TEXCOORD0){R r;r.p.w=1; for(int i=0;i<3;++i) r.p.xyz=t.xyz*i;return r;}'),
        ('read_modify', 'struct R {float4 p:COLOR;}; R main(float4 t:TEXCOORD0){R r;r.p=t; r.p.xy=r.p.yx; r.p.z=r.p.x;return r;}'),
        ('shared', 'struct R {float4 p:COLOR;}; R main(float4 t:TEXCOORD0){R r;r.p=t*2; float4 saved=r.p; r.p.xy=t.yx; r.p+=saved;return r;}'),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        containers = []
        for name, body in cases:
            blob = compile_fp(body, name, work)
            if blob is not None:
                containers.append((name, blob))
        return sweep('vecinsert', containers)


# PER-BRANCH COVERAGE.  Each branch's sweep covers exactly the checkers wired
# on that branch; the sets are cumulative along the branch stack (#394 is the
# base, #395 adds its own, #396 adds its own), so every branch passes alone.
SWEEPS_394 = {
    'dead-texture': sweep_dead_texture,
    'mrt_output': sweep_mrt,
    'entry_sampler': sweep_entry_sampler,
    'generic_sampler': sweep_generic_sampler,
    'entry_array_value': sweep_entry_array_value,
    'nested_struct': sweep_nested_struct,
    'computed-lane-insert': lambda: sweep_shell_row('computed-lane-insert', 'fp_computed_lane_insert_f.cg'),
    'direct-sqrt': lambda: sweep_shell_row('direct-sqrt', 'fp_sqrt_direct_f.cg'),
    'dot-width': lambda: sweep_shell_row('dot-width', 'fp_dot4_width_f.cg'),
    'depth-export': lambda: sweep_shell_row('depth-export', 'fp_depth_export_f.cg'),
    'divr-opcode': lambda: sweep_shell_row('divr-opcode', 'fp_divr_scalar_f.cg'),
    'half-precision': lambda: sweep_shell_row('half-precision', 'fp_half_cast_f.cg'),
    'insert-lane-of-vector': lambda: sweep_shell_row('insert-lane-of-vector', 'fp_insert_lanes_of_vector_f.cg'),
    'fp-sources': sweep_fp_sources,
}
SWEEPS_395 = dict(SWEEPS_394, **{
    'pow_constant': sweep_pow,
    'sampler_array': sweep_sampler_array,
    'sampler_binding': sweep_sampler_binding,
    'struct_field_update': sweep_struct_field_update,
})
SWEEPS_396 = dict(SWEEPS_394, **{
    'tex1d': sweep_tex1d,
    'vecinsert': sweep_vecinsert,
})
SWEEPS = {
    '394': SWEEPS_394,
    '395': SWEEPS_395,
    '396': SWEEPS_396,
}

if __name__ == '__main__':
    if NAME in SWEEPS:
        sys.exit(sum(s() for s in SWEEPS[NAME].values()))
    if NAME == 'all':
        sys.exit(sum(s() for s in SWEEPS_394.values()))
    if NAME in SWEEPS_394:
        sys.exit(SWEEPS_394[NAME]())
    if NAME in SWEEPS_395:
        sys.exit(SWEEPS_395[NAME]())
    if NAME in SWEEPS_396:
        sys.exit(SWEEPS_396[NAME]())
    sys.exit('unknown sweep: ' + NAME)