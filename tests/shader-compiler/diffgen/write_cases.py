"""Differential shader write/assignment test generator (Half 1).

Crosses TARGET x WRITE x PLACE x TYPE x PROFILE on rsx-cg-compiler, comparing
Form A (construct under test) against Form B (plain float4 reference program)
evaluated numerically with vp_pow_vector_check and fp_eval.
"""
import math
from pathlib import Path
import subprocess
import sys
import tempfile

_SHADER_TEST_DIR = Path(__file__).resolve().parent.parent
if str(_SHADER_TEST_DIR) not in sys.path:
    sys.path.insert(0, str(_SHADER_TEST_DIR))
import fp_eval  # noqa: E402
from vp_pow_vector_check import evaluate as evaluate_vp  # noqa: E402

CREATE_BELOW_NORMAL = 0x00004000 if sys.platform == "win32" else 0
_SUBPROC_KW = {"creationflags": CREATE_BELOW_NORMAL} if sys.platform == "win32" else {}

# Input vectors: zero, negative, fractional, both signs on b.x (branch arm) and a.x.
# All multiples of 1/16 -> exact in binary32, binary16, and (for SMALL_VECS) fx12 [-2, 2).
STD_VECS = [
    ([0.0, 0.0, 0.0, 0.0],       [ 0.5, -0.5,  0.25,  0.75], [ 0.25,  0.5, -0.75,  1.25], [-0.5,  0.25,  0.75, -0.25]),
    ([1.75, -1.25, 0.5, -0.75],  [ 0.75,  0.5, -0.25,  0.5], [-1.25,  0.75,  0.5, -0.25], [ 0.25, -0.75,  0.5,  1.0]),
    ([-1.75, 1.25, -0.75, 0.25], [-0.75, -0.5,  0.5, -0.25], [ 0.75, -0.25,  1.5, -1.0],  [-0.75,  0.5, -0.25,  0.75]),
    ([0.25, 0.0, -2.25, 1.5],    [-0.25,  0.75, -0.5,  0.25], [ 0.0,  -1.5,  0.25,  0.75], [ 0.5,  0.0,  -0.5,  0.25]),
]

# Stay well inside [-1.75, 1.75] through mul+add so fixed (fx12 [-2, 2)) never clips.
SMALL_VECS = [
    ([0.0, 0.0, 0.0, 0.0],        [ 0.25, -0.25,  0.25,  0.5],  [ 0.25,  0.25, -0.25,  0.5],  [-0.25,  0.25,  0.5, -0.25]),
    ([0.5, -0.25, 0.25, -0.5],    [ 0.5,   0.25, -0.25,  0.25], [-0.25,  0.5,   0.25, -0.25], [ 0.25, -0.5,   0.25,  0.5]),
    ([-0.5, 0.25, -0.25, 0.25],   [-0.5,  -0.25,  0.25, -0.25], [ 0.25, -0.25,  0.5,  -0.5],  [-0.5,   0.25, -0.25,  0.25]),
]


def lower_priority():
    if sys.platform == 'win32':
        try:
            import ctypes
            k32 = ctypes.windll.kernel32
            k32.SetPriorityClass(k32.GetCurrentProcess(), CREATE_BELOW_NORMAL)
        except Exception:
            pass


def cg_type(base, dim):
    if base == 'uint':
        return 'unsigned int'
    return base if dim == 1 else f'{base}{dim}'


def swz(dim):
    return ['', '.x', '.xy', '.xyz', ''][dim]


def pad_to_f4(expr, base, dim):
    if base == 'bool':
        expr = f'{cg_type("float", dim)}({expr})'
    elif base != 'float':
        expr = f'{cg_type("float", dim)}({expr})'
    if dim == 4:
        return expr
    if dim == 3:
        return f'float4({expr}, 0.5)'
    if dim == 2:
        return f'float4({expr}, 0.5, -0.25)'
    return f'float4({expr}, ({expr}) + 0.5, ({expr}) * 0.5, 0.25)'


def narrow_from_f4(expr, base, dim):
    s = f'({expr}){swz(dim)}' if dim < 4 else expr
    if base == 'float':
        return s
    if base == 'bool':
        z = '0.0' if dim == 1 else f'float{dim}(' + ','.join(['0.0'] * dim) + ')'
        return f'({s} > {z})'
    if base == 'half' or base == 'fixed':
        return f'{cg_type(base, dim)}({s})'
    if base == 'int':
        return s  # implicit float -> int conversion (intentionally uncast!)
    if base == 'uint':
        return '-1'
    raise ValueError(base)


def lit_scalar(val, base):
    if base == 'bool':
        return 'true' if val > 0 else 'false'
    if base == 'int':
        return str(val)
    if base == 'uint':
        return '-1'
    if base == 'half':
        return f'{val}h'
    return str(val)


def lit_vec(vals, base, dim):
    if dim == 1:
        return lit_scalar(vals[0], base)
    elems = ', '.join(lit_scalar(v, base) for v in vals[:dim])
    return f'{cg_type(base, dim)}({elems})'


def trunc_cg(expr):
    """Exact float->int truncation toward zero using plain float ops (works on VP & FP)."""
    return f'(({expr}) >= 0.0 ? floor({expr}) : -floor(-({expr})))'


def trunc_cg_vec(expr, dim):
    if dim == 1:
        return trunc_cg(expr)
    lanes = ['x', 'y', 'z', 'w'][:dim]
    return f'float{dim}(' + ', '.join(trunc_cg(f'({expr}).{l}') for l in lanes) + ')'


def make_write_stmt(lhs, write_kind, base, dim, rhs_vec, rhs_scalar_val, second_lhs=None, alt=False):
    """Build a Cg statement for the requested WRITE kind on `lhs`."""
    # Component letters available for this dim
    if dim == 4:
        c1 = 'w' if not alt else 'y'
        c_sev = 'xyz' if not alt else 'yzw'
        r_sev = 'wzy' if not alt else 'zyx'
        c_dbl = 'wz.x' if not alt else 'xy.y'  # selects w (or y)
    elif dim == 3:
        c1 = 'z' if not alt else 'y'
        c_sev = 'xz' if not alt else 'yz'
        r_sev = 'zy' if not alt else 'xy'
        c_dbl = 'zy.x' if not alt else 'xy.y'  # selects z (or y)
    elif dim == 2:
        c1 = 'y' if not alt else 'x'
        c_sev = 'xy'
        r_sev = 'yx'
        c_dbl = 'yx.x' if not alt else 'xy.x'  # selects y (or x)
    else:
        c1 = 'x'
        c_sev = None
        r_sev = None
        c_dbl = None

    s_val = lit_scalar(rhs_scalar_val if not alt else -rhs_scalar_val, base)
    v_rhs = narrow_from_f4(rhs_vec, base, dim)

    if write_kind == 'whole':
        if base == 'bool':
            return f'{lhs} = {v_rhs};'
        if base == 'int':
            return f'{lhs} = {rhs_vec}{swz(dim)};'  # uncast float -> int
        return f'{lhs} = {v_rhs};'
    if write_kind == 'one_comp':
        if dim == 1:
            return f'{lhs}.x = {s_val};'
        return f'{lhs}.{c1} = {s_val};'
    if write_kind == 'sev_comp':
        if dim < 2:
            return None
        r = narrow_from_f4(f'({rhs_vec}).{r_sev}', base, len(c_sev))
        if base == 'int':
            r = f'({rhs_vec}).{r_sev}'
        return f'{lhs}.{c_sev} = {r};'
    if write_kind == 'two_sel':
        if dim < 2:
            return None
        return f'{lhs}.{c_dbl} = {s_val};'
    if write_kind == 'compound':
        if base == 'bool':
            return None
        delta = lit_scalar(0.25 if base in ('float', 'half', 'fixed') else 1, base)
        if dim == 1:
            return f'{lhs} += {delta};'
        return f'{lhs}.{c1} += {delta};'
    if write_kind == 'increment':
        if base == 'bool':
            return None
        if dim == 1:
            return f'{lhs}++;'
        return f'{lhs}.{c1}++;'
    if write_kind == 'chained':
        if not second_lhs or base == 'bool':
            return None
        if dim == 1:
            return f'{lhs} = {second_lhs} = {s_val};'
        return f'{lhs}.{c1} = {second_lhs}.x = {s_val};'
    return None


def make_oracle_stmt(lhs, write_kind, base, dim, rhs_vec, rhs_scalar_val, second_lhs=None, alt=False):
    """Plain-float4 simple-whole-assignment equivalent of make_write_stmt!

    Always produces a whole assignment `lhs = float4(...);` with no swizzle-writes,
    no compound ops, no double swizzles, no structs, no arrays!
    """
    if dim == 4:
        c1_idx = 3 if not alt else 1
        sev_map = ([3, 2, 1], [0, 1, 2]) if not alt else ([2, 1, 0], [1, 2, 3])
        dbl_idx = 3 if not alt else 1
    elif dim == 3:
        c1_idx = 2 if not alt else 1
        sev_map = ([2, 1], [0, 2]) if not alt else ([0, 1], [1, 2])
        dbl_idx = 2 if not alt else 1
    elif dim == 2:
        c1_idx = 1 if not alt else 0
        sev_map = ([1, 0], [0, 1])
        dbl_idx = 1 if not alt else 0
    else:
        c1_idx = 0
        sev_map = None
        dbl_idx = 0

    lanes = ['x', 'y', 'z', 'w']
    eff_val = rhs_scalar_val if not alt else -rhs_scalar_val
    s_num = (1.0 if (eff_val > 0) else 0.0) if base == 'bool' else (
        float(int(eff_val)) if base == 'int' else
        float(eff_val)
    )

    def whole_rhs():
        if base == 'bool':
            return 'float4(' + ', '.join(
                f'(({rhs_vec}).{lanes[j]} > 0.0 ? 1.0 : 0.0)' if j < dim else f'{lhs}.{lanes[j]}'
                for j in range(4)
            ) + ')'
        if base == 'int':
            return 'float4(' + ', '.join(
                trunc_cg(f'({rhs_vec}).{lanes[j]}') if j < dim else f'{lhs}.{lanes[j]}'
                for j in range(4)
            ) + ')'
        return 'float4(' + ', '.join(
            f'({rhs_vec}).{lanes[j]}' if j < dim else f'{lhs}.{lanes[j]}'
            for j in range(4)
        ) + ')'

    if write_kind == 'whole':
        return f'{lhs} = {whole_rhs()};'
    if write_kind in ('one_comp', 'two_sel'):
        idx = c1_idx if write_kind == 'one_comp' else dbl_idx
        parts = [f'{s_num}' if j == idx else f'{lhs}.{lanes[j]}' for j in range(4)]
        return f'{lhs} = float4(' + ', '.join(parts) + ');'
    if write_kind == 'sev_comp':
        src_idxs, dst_idxs = sev_map
        rmap = dict(zip(dst_idxs, src_idxs))
        parts = []
        for j in range(4):
            if j in rmap:
                sj = lanes[rmap[j]]
                if base == 'bool':
                    parts.append(f'(({rhs_vec}).{sj} > 0.0 ? 1.0 : 0.0)')
                elif base == 'int':
                    parts.append(trunc_cg(f'({rhs_vec}).{sj}'))
                else:
                    parts.append(f'({rhs_vec}).{sj}')
            else:
                parts.append(f'{lhs}.{lanes[j]}')
        return f'{lhs} = float4(' + ', '.join(parts) + ');'
    if write_kind == 'compound':
        delta = 0.25 if base in ('float', 'half', 'fixed') else 1.0
        parts = [f'{lhs}.{lanes[j]} + {delta}' if j == c1_idx else f'{lhs}.{lanes[j]}' for j in range(4)]
        return f'{lhs} = float4(' + ', '.join(parts) + ');'
    if write_kind == 'increment':
        parts = [f'{lhs}.{lanes[j]} + 1.0' if j == c1_idx else f'{lhs}.{lanes[j]}' for j in range(4)]
        return f'{lhs} = float4(' + ', '.join(parts) + ');'
    if write_kind == 'chained':
        p1 = [f'{s_num}' if j == c1_idx else f'{lhs}.{lanes[j]}' for j in range(4)]
        p2 = [f'{s_num}' if j == 0 else f'{second_lhs}.{lanes[j]}' for j in range(4)]
        return f'{second_lhs} = float4(' + ', '.join(p2) + '); ' + f'{lhs} = float4(' + ', '.join(p1) + ');'
    raise ValueError(write_kind)


def wrap_place(place, stmt1, stmt2, cond_expr, ret_expr_early, stage, is_void_out=False):
    """Wrap write statement(s) in the requested PLACE control-flow construct."""
    if place == 'straight':
        return stmt1
    if place == 'if':
        return f'if ({cond_expr} > 0.0) {{ {stmt1} }}'
    if place == 'if_else':
        return f'if ({cond_expr} > 0.0) {{ {stmt1} }} else {{ {stmt2} }}'
    if place == 'unrolled_loop':
        return f'for (int _n = 0; _n < 3; _n++) {{ {stmt1} }}'
    if place == 'runtime_loop':
        return f'for (float _k = 0.0; _k < count; _k += 1.0) {{ {stmt1} }}'
    if place == 'after_early_return':
        if is_void_out:
            return f'if ({cond_expr} > 0.0) {{ {stmt1} {ret_expr_early} return; }}'
        return f'if ({cond_expr} > 0.0) {{ {stmt1} return {ret_expr_early}; }}'
    raise ValueError(place)


def oracle_shader(stage, place, base, dim, write_kind, rhs_scalar_val, use_chained=False,
                  out_only=False, early_uses_alt=False):
    """Generate a rock-solid plain-float4 Form B oracle shader."""
    cnt_param = ', float count : TEXCOORD4' if place == 'runtime_loop' else ''
    init_la = 'float4 la = ' + (
        'float4(' + ', '.join(
            f'(a.{l} > 0.0 ? 1.0 : 0.0)' if base == 'bool' else
            trunc_cg(f'a.{l}') if base == 'int' else f'a.{l}'
            for l in 'xyzw'
        ) + ')'
    ) + ';'
    init_lb = 'float4 lb = ' + (
        'float4(' + ', '.join(
            f'(c.{l} > 0.0 ? 1.0 : 0.0)' if base == 'bool' else
            trunc_cg(f'c.{l}') if base == 'int' else f'c.{l}'
            for l in 'xyzw'
        ) + ')'
    ) + ';'

    s1 = make_oracle_stmt('la', write_kind, base, dim, 'c', rhs_scalar_val,
                          second_lhs=('lb' if use_chained else None), alt=False)
    s2 = make_oracle_stmt('la', write_kind, base, dim, 'c', rhs_scalar_val,
                          second_lhs=('lb' if use_chained else None), alt=True)

    # Compute padded 4-vector from la (matching pad_to_f4(X, base, dim))
    if dim == 4:
        la4 = 'la'
        lb4 = 'lb'
    elif dim == 3:
        la4 = 'float4(la.xyz, 0.5)'
        lb4 = 'float4(lb.xyz, 0.5)'
    elif dim == 2:
        la4 = 'float4(la.xy, 0.5, -0.25)'
        lb4 = 'float4(lb.xy, 0.5, -0.25)'
    else:
        la4 = 'float4(la.x, la.x + 0.5, la.x * 0.5, 0.25)'
        lb4 = 'float4(lb.x, lb.x + 0.5, lb.x * 0.5, 0.25)'

    if out_only:
        final_expr = la4
        early_expr = f'({la4}) * b'
    elif use_chained:
        final_expr = f'({la4}) * b + ({lb4})'
        early_expr = f'({la4}) + ({lb4})'
    else:
        final_expr = f'({la4}) * b + ({la4})'
        early_expr = f'({la4}) * b'

    if place == 'in_helper':
        # Pure plain-float4 body (no helper needed in Form B, same semantics!)
        body_core = s1
    elif place == 'after_early_return':
        if stage == 'vp':
            body_core = wrap_place(place, s1, s2, 'b.x', f'op = p; col = {early_expr};', stage, is_void_out=True)
        else:
            body_core = wrap_place(place, s1, s2, 'b.x', early_expr, stage, is_void_out=False)
    else:
        body_core = wrap_place(place, s1, s2, 'b.x', early_expr, stage, is_void_out=(stage == 'vp'))

    if stage == 'vp':
        return (
            f'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, '
            f'float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}, '
            f'out float4 op : POSITION, out float4 col : COLOR0) '
            f'{{ {init_la} {init_lb} {body_core} op = p; col = {final_expr}; }}'
        )
    else:
        return (
            f'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, '
            f'float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}) : COLOR '
            f'{{ {init_la} {init_lb} {body_core} return {final_expr}; }}'
        )


def gen_standard_case(stage, target, write_kind, place, base, dim):
    """Generate (case_dict) for standard TARGET x WRITE x PLACE x TYPE x PROFILE."""
    if base == 'uint':
        return None  # uint has its own dedicated cases below
    if write_kind in ('whole_struct', 'decl_init'):
        return None  # dedicated generators below
    if write_kind in ('sev_comp', 'two_sel') and dim < 2:
        return None
    if write_kind in ('compound', 'increment', 'chained') and base == 'bool':
        return None

    # Fixed needs smaller RHS so fx12 [-2, 2) never saturates
    rhs_val = 0.5 if base in ('float', 'half', 'fixed') else (2 if base == 'int' else 1)
    if write_kind == 'increment' and base == 'fixed':
        return None  # +1.0 repeated 3x overflows fx12 [-2, 2)
    T = cg_type(base, dim)
    cnt_param = ', float count : TEXCOORD4' if place == 'runtime_loop' else ''
    use_chained = (write_kind == 'chained')
    out_only = target in ('out_param', 'out_param_nosem', 'out_struct_member', 'out_struct_nosem', 'out_struct_multi')

    if out_only and (base != 'float' or dim != 4):
        return None  # outputs are float4 COLOR0
    if target in ('matrix_row', 'matrix_input_row') and (base != 'float' or dim != 4):
        return None
    if target == 'out_struct_multi' and stage != 'fp':
        return None
    if target in ('out_param_nosem', 'out_struct_nosem') and write_kind not in ('whole', 'one_comp'):
        return None
    if target in ('out_param_nosem', 'out_struct_nosem') and place not in ('straight', 'if'):
        return None
    if target == 'out_struct_multi' and place not in ('straight', 'if'):
        return None
    if target == 'out_struct_multi' and write_kind not in ('whole', 'one_comp'):
        return None
    if target == 'out_struct_nosem' and stage == 'fp':
        return None  # K8 is VP; FP unsemantic multi-out is covered by out_param_nosem
    if target in ('helper_out', 'helper_inout') and place == 'in_helper':
        return None  # already in a helper

    # Build Form B oracle
    b_src = oracle_shader(stage, place, base, dim, write_kind, rhs_val,
                          use_chained=use_chained, out_only=out_only)

    # Helper to build Form A per TARGET
    vp_pos_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
    vp_out_sig = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''
    fp_ret_sig = ' : COLOR' if stage == 'fp' else ''
    ret_type = 'void' if stage == 'vp' else 'float4'

    init_a = narrow_from_f4('a', base, dim)
    init_c = narrow_from_f4('c', base, dim)

    def finish_expr(x_expr, y_expr=None):
        px = pad_to_f4(x_expr, base, dim)
        if use_chained and y_expr is not None:
            py = pad_to_f4(y_expr, base, dim)
            return f'({px}) * b + ({py})', f'({px}) + ({py})'
        return f'({px}) * b + ({px})', f'({px}) * b'

    # --- TARGET 1: local ---
    if target == 'local':
        s1 = make_write_stmt('v', write_kind, base, dim, 'c', rhs_val, 'v2' if use_chained else None, False)
        s2 = make_write_stmt('v', write_kind, base, dim, 'c', rhs_val, 'v2' if use_chained else None, True)
        if not s1: return None
        fe, ee = finish_expr('v', 'v2')
        if place == 'in_helper':
            hdecl = f'float4 h(float4 a, float4 b, float4 c) {{ {T} v = {init_a}; {T} v2 = {init_c}; {s1} return {fe}; }}'
            if stage == 'vp':
                a_src = f'{hdecl} void main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}) {{ op = p; col = h(a, b, c); }}'
            else:
                a_src = f'{hdecl} float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ return h(a, b, c); }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {T} v = {init_a}; {T} v2 = {init_c}; {body} {tail} }}'

    # --- TARGET 2: struct_member (local struct) ---
    elif target == 'struct_member':
        s1 = make_write_stmt('m.x', write_kind, base, dim, 'c', rhs_val, 'm.y' if use_chained else None, False)
        s2 = make_write_stmt('m.x', write_kind, base, dim, 'c', rhs_val, 'm.y' if use_chained else None, True)
        if not s1: return None
        sdef = f'struct S {{ {T} x; {T} y; }};'
        fe, ee = finish_expr('m.x', 'm.y')
        if place == 'in_helper':
            hdecl = f'{sdef} float4 h(float4 a, float4 b, float4 c) {{ S m; m.x = {init_a}; m.y = {init_c}; {s1} return {fe}; }}'
            if stage == 'vp':
                a_src = f'{hdecl} void main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}) {{ op = p; col = h(a, b, c); }}'
            else:
                a_src = f'{hdecl} float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ return h(a, b, c); }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{sdef} {ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ S m; m.x = {init_a}; m.y = {init_c}; {body} {tail} }}'

    # --- TARGET 3a: nested_member (local copy of nested input struct — hits K3!) ---
    elif target == 'nested_input_copy':
        if base == 'bool': return None  # bool varying invalid
        if base == 'int': return None   # int varying semantics differ
        if stage == 'vp':
            sdef = f'struct K {{ {T} a : TEXCOORD0; {T} c : TEXCOORD2; }}; struct I {{ float4 p : POSITION; K k; float4 b : TEXCOORD1; float4 d : TEXCOORD3; }};'
            in_sig = f'I i{cnt_param}'
        else:
            sdef = f'struct K {{ {T} a : TEXCOORD0; {T} c : TEXCOORD2; }}; struct I {{ K k; float4 b : TEXCOORD1; float4 d : TEXCOORD3; }};'
            in_sig = f'I i{cnt_param}'
        s1 = make_write_stmt('l.k.a', write_kind, base, dim, 'float4(l.k.c)' if dim==4 else 'i.d', rhs_val, 'l.k.c' if use_chained else None, False)
        s2 = make_write_stmt('l.k.a', write_kind, base, dim, 'float4(l.k.c)' if dim==4 else 'i.d', rhs_val, 'l.k.c' if use_chained else None, True)
        if not s1 or dim != 4: return None
        # Rebuild with exact c = TEXCOORD2
        s1 = make_write_stmt('l.k.a', write_kind, base, dim, 'float4(i.k.c)', rhs_val, 'l.k.c' if use_chained else None, False)
        s2 = make_write_stmt('l.k.a', write_kind, base, dim, 'float4(i.k.c)', rhs_val, 'l.k.c' if use_chained else None, True)
        fe = 'float4(l.k.a) * i.b + float4(l.k.c)' if use_chained else 'float4(l.k.a) * i.b + float4(l.k.a)'
        ee = 'float4(l.k.a) + float4(l.k.c)' if use_chained else 'float4(l.k.a) * i.b'
        if place == 'in_helper':
            hdecl = f'{sdef} float4 h(I x) {{ return float4(x.k.a) * x.b + float4(x.k.a); }}' if not use_chained else f'{sdef} float4 h(I x) {{ return float4(x.k.a) * x.b + float4(x.k.c); }}'
            tail = 'op = i.p; col = h(l);' if stage == 'vp' else 'return h(l);'
            a_src = f'{hdecl} {ret_type} main({in_sig}{vp_out_sig}){fp_ret_sig} {{ I l = i; {s1} {tail} }}'
        else:
            er = f'op = i.p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'i.b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = i.p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{sdef} {ret_type} main({in_sig}{vp_out_sig}){fp_ret_sig} {{ I l = i; {body} {tail} }}'

    # --- TARGET 3b: nested_member (nested local struct) ---
    elif target == 'nested_local':
        s1 = make_write_stmt('m.k.x', write_kind, base, dim, 'c', rhs_val, 'm.k.y' if use_chained else None, False)
        s2 = make_write_stmt('m.k.x', write_kind, base, dim, 'c', rhs_val, 'm.k.y' if use_chained else None, True)
        if not s1: return None
        sdef = f'struct K {{ {T} x; {T} y; }}; struct S {{ K k; }};'
        fe, ee = finish_expr('m.k.x', 'm.k.y')
        if place == 'in_helper':
            hdecl = f'{sdef} float4 h(float4 a, float4 b, float4 c) {{ S m; m.k.x = {init_a}; m.k.y = {init_c}; {s1} return {fe}; }}'
            if stage == 'vp':
                a_src = f'{hdecl} void main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}) {{ op = p; col = h(a, b, c); }}'
            else:
                a_src = f'{hdecl} float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ return h(a, b, c); }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{sdef} {ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ S m; m.k.x = {init_a}; m.k.y = {init_c}; {body} {tail} }}'

    # --- TARGET 4: input_param (direct entry parameter) ---
    elif target == 'input_param':
        if base in ('bool', 'int'): return None  # non-float varying input semantics
        s1 = make_write_stmt('a', write_kind, base, dim, 'c', rhs_val, 'c' if use_chained else None, False)
        s2 = make_write_stmt('a', write_kind, base, dim, 'c', rhs_val, 'c' if use_chained else None, True)
        if not s1: return None
        fe, ee = finish_expr('a', 'c')
        c_ty = T if use_chained else 'float4'
        if place == 'in_helper':
            hdecl = f'float4 h({T} a, float4 b, {c_ty} c) {{ {s1} return {fe}; }}'
            if stage == 'vp':
                a_src = f'{hdecl} void main({vp_pos_in}{T} a : TEXCOORD0, float4 b : TEXCOORD1, {c_ty} c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}) {{ op = p; col = h(a, b, c); }}'
            else:
                a_src = f'{hdecl} float4 main({T} a : TEXCOORD0, float4 b : TEXCOORD1, {c_ty} c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ return h(a, b, c); }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{ret_type} main({vp_pos_in}{T} a : TEXCOORD0, float4 b : TEXCOORD1, {c_ty} c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {body} {tail} }}'

    # --- TARGET 5: input_struct (struct entry input member — hits K2!) ---
    elif target == 'input_struct':
        if base in ('bool', 'int'): return None
        c_ty = T if use_chained else 'float4'
        if stage == 'vp':
            sdef = f'struct I {{ float4 p : POSITION; {T} a : TEXCOORD0; float4 b : TEXCOORD1; {c_ty} c : TEXCOORD2; float4 d : TEXCOORD3; }};'
        else:
            sdef = f'struct I {{ {T} a : TEXCOORD0; float4 b : TEXCOORD1; {c_ty} c : TEXCOORD2; float4 d : TEXCOORD3; }};'
        c_rhs = 'float4(i.c)' if (use_chained and dim == 4) else ('i.c' if not use_chained else None)
        if c_rhs is None: return None
        s1 = make_write_stmt('i.a', write_kind, base, dim, c_rhs, rhs_val, 'i.c' if use_chained else None, False)
        s2 = make_write_stmt('i.a', write_kind, base, dim, c_rhs, rhs_val, 'i.c' if use_chained else None, True)
        if not s1: return None
        px = pad_to_f4('i.a', base, dim)
        py = pad_to_f4('i.c', base, dim) if use_chained else None
        fe = f'({px}) * i.b + ({py})' if use_chained else f'({px}) * i.b + ({px})'
        ee = f'({px}) + ({py})' if use_chained else f'({px}) * i.b'
        if place == 'in_helper':
            hdecl = f'{sdef} float4 h(I x) {{ return {fe.replace("i.", "x.")}; }}'
            tail = 'op = i.p; col = h(i);' if stage == 'vp' else 'return h(i);'
            a_src = f'{hdecl} {ret_type} main(I i{vp_out_sig}){fp_ret_sig} {{ {s1} {tail} }}'
        else:
            er = f'op = i.p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'i.b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = i.p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{sdef} {ret_type} main(I i{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {body} {tail} }}'

    # --- TARGET 6: out_param (entry out parameter with semantic COLOR0) ---
    elif target == 'out_param':
        if use_chained: return None
        s1 = make_write_stmt('col', write_kind, base, dim, 'c', rhs_val, None, False)
        s2 = make_write_stmt('col', write_kind, base, dim, 'c', rhs_val, None, True)
        if not s1: return None
        if place == 'in_helper':
            return None
        if stage == 'vp':
            er = 'op = p; col = col * b;'
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=True)
            a_src = f'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}, out float4 op : POSITION, out float4 col : COLOR0) {{ op = p; col = a; {body} }}'
        else:
            er = 'col = col * b;'
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=True)
            a_src = f'void main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}, out float4 col : COLOR0) {{ col = a; {body} }}'

    # --- TARGET 7: out_param_nosem (hits K8 on VP, K9 on FP!) ---
    elif target == 'out_param_nosem':
        if use_chained: return None
        s1 = make_write_stmt('col', write_kind, base, dim, 'c', rhs_val, None, False)
        s2 = make_write_stmt('col', write_kind, base, dim, 'c', rhs_val, None, True)
        if not s1: return None
        body = wrap_place(place, s1, s2, 'b.x', '', stage, is_void_out=True)
        if stage == 'vp':
            a_src = f'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col) {{ op = p; col = a; {body} }}'
        else:
            # Two unsemantic FP outputs: col gets our expected value, other gets d (distinct!); K9 overwrites COLOR0 with other!
            a_src = f'void main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 col, out float4 other) {{ col = a; {body} other = d; }}'

    # --- TARGET 8: out_struct_member (hits K4, K5!) ---
    elif target == 'out_struct_member':
        if use_chained: return None
        if place == 'in_helper': return None
        if stage == 'vp':
            sdef = 'struct O { float4 op : POSITION; float4 col : COLOR0; };'
            # For one_comp/sev_comp in straight: write ONLY by components (hits K4!)
            if write_kind == 'one_comp' and place == 'straight':
                # Initialize col.xyz = a.xyz; col.w = 0.5; (pure component writes, never whole o.col = ...!)
                a_src = f'{sdef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out O o) {{ o.op = p; o.col.xyz = a.xyz; o.col.w = 0.5; }}'
            elif write_kind == 'sev_comp' and place == 'straight':
                a_src = f'{sdef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out O o) {{ o.op = p; o.col.xyz = c.wzy; o.col.w = a.w; }}'
            else:
                s1 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, False)
                s2 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, True)
                if not s1: return None
                if write_kind == 'whole' and place == 'if':
                    # Also test writing o.col directly in if/else without pre-init (K5 classic!)
                    body = wrap_place(place, s1, s2, 'b.x', 'o.col = o.col * b;', stage, is_void_out=True)
                    a_src = f'{sdef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}, out O o) {{ o.op = p; o.col = a; {body} }}'
                elif write_kind == 'whole' and place == 'if_else':
                    # Classic K5: o.col written inside both arms of if/else, no pre-write!
                    a_src = f'{sdef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out O o) {{ o.op = p; if (b.x > 0.0) {{ o.col = c; }} else {{ o.col = a; }} }}'
                    b_src = 'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col : COLOR0) { float4 la = a; if (b.x > 0.0) { la = c; } else { la = a; } op = p; col = la; }'
                else:
                    body = wrap_place(place, s1, s2, 'b.x', 'o.col = o.col * b;', stage, is_void_out=True)
                    a_src = f'{sdef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}, out O o) {{ o.op = p; o.col = a; {body} }}'
        else:
            sdef = 'struct O { float4 col : COLOR0; };'
            s1 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, False)
            s2 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, True)
            if not s1: return None
            body = wrap_place(place, s1, s2, 'b.x', 'o.col = o.col * b;', stage, is_void_out=True)
            a_src = f'{sdef} void main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}, out O o) {{ o.col = a; {body} }}'

    # --- TARGET 8b: out_struct_multi (FP out struct + second output -> hits K6!) ---
    elif target == 'out_struct_multi':
        if use_chained: return None
        sdef = 'struct O { float4 col : COLOR0; };'
        s1 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, False)
        s2 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, True)
        if not s1: return None
        body = wrap_place(place, s1, s2, 'b.x', '', stage, is_void_out=True)
        a_src = f'{sdef} void main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out O o, out float4 extra : COLOR1) {{ o.col = a; {body} extra = d; }}'

    # --- TARGET 8c: out_struct_nosem (VP out struct member without semantic -> hits K8!) ---
    elif target == 'out_struct_nosem':
        if use_chained: return None
        sdef = 'struct O { float4 op : POSITION; float4 col; };'
        s1 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, False)
        s2 = make_write_stmt('o.col', write_kind, base, dim, 'c', rhs_val, None, True)
        if not s1: return None
        body = wrap_place(place, s1, s2, 'b.x', '', stage, is_void_out=True)
        a_src = f'{sdef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out O o) {{ o.op = p; o.col = a; {body} }}'

    # --- TARGET 9: array_elem (local array element) ---
    elif target == 'array_elem':
        s1 = make_write_stmt('arr[0]', write_kind, base, dim, 'c', rhs_val, 'arr[1]' if use_chained else None, False)
        s2 = make_write_stmt('arr[0]', write_kind, base, dim, 'c', rhs_val, 'arr[1]' if use_chained else None, True)
        if not s1: return None
        fe, ee = finish_expr('arr[0]', 'arr[1]')
        if place == 'in_helper':
            hdecl = f'float4 h(float4 a, float4 b, float4 c) {{ {T} arr[2]; arr[0] = {init_a}; arr[1] = {init_c}; {s1} return {fe}; }}'
            if stage == 'vp':
                a_src = f'{hdecl} void main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}) {{ op = p; col = h(a, b, c); }}'
            else:
                a_src = f'{hdecl} float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ return h(a, b, c); }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {T} arr[2]; arr[0] = {init_a}; arr[1] = {init_c}; {body} {tail} }}'

    # --- TARGET 10a: matrix_row (local float4x4 row) ---
    elif target == 'matrix_row':
        s1 = make_write_stmt('m[0]', write_kind, base, dim, 'c', rhs_val, 'm[1]' if use_chained else None, False)
        s2 = make_write_stmt('m[0]', write_kind, base, dim, 'c', rhs_val, 'm[1]' if use_chained else None, True)
        if not s1: return None
        fe, ee = finish_expr('m[0]', 'm[1]')
        minit = 'float4x4 m = float4x4(a, c, b, d);'
        if place == 'in_helper':
            hdecl = f'float4 h(float4 a, float4 b, float4 c, float4 d) {{ {minit} {s1} return {fe}; }}'
            if stage == 'vp':
                a_src = f'{hdecl} void main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}) {{ op = p; col = h(a, b, c, d); }}'
            else:
                a_src = f'{hdecl} float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ return h(a, b, c, d); }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {minit} {body} {tail} }}'

    # --- TARGET 10b: matrix_input_row (input struct float4x4 member — hits K7!) ---
    elif target == 'matrix_input_row':
        if use_chained: return None
        if place not in ('straight', 'if'): return None
        if write_kind not in ('whole', 'one_comp'): return None
        if stage == 'vp':
            sdef = 'struct I { float4 p : POSITION; float4x4 m : TEXCOORD0; };'
            ret_d = 'op = i.p; col = i.m[0] * i.m[1] + i.m[0];'
        else:
            sdef = 'struct I { float4x4 m : TEXCOORD0; };'
            ret_d = 'return i.m[0] * i.m[1] + i.m[0];'
        s1 = make_write_stmt('i.m[0]', write_kind, base, dim, 'i.m[2]', rhs_val, None, False)
        s2 = make_write_stmt('i.m[0]', write_kind, base, dim, 'i.m[2]', rhs_val, None, True)
        body = wrap_place(place, s1, s2, 'i.m[1].x', '', stage, is_void_out=(stage == 'vp'))
        a_src = f'{sdef} {ret_type} main(I i{vp_out_sig}){fp_ret_sig} {{ {body} {ret_d} }}'

    # --- TARGET 11: helper_out ---
    elif target == 'helper_out':
        if use_chained: return None
        # Helper `out` parameter starts uninitialized, so only `whole` (and `one_comp` after init inside helper) is well-defined
        if write_kind == 'whole':
            s1 = make_write_stmt('x', 'whole', base, dim, 'c', rhs_val, None, False)
            h1 = f'void hw(out {T} x, float4 c) {{ {s1} }}'
            call1 = 'hw(v, c);'
            h2 = f'void hw2(out {T} x, float4 c) {{ {make_write_stmt("x", "whole", base, dim, "c", rhs_val, None, True)} }}'
            call2 = 'hw2(v, c);'
        else:
            # Initialize x inside helper from passed a, then do component write on out param x!
            s1 = make_write_stmt('x', write_kind, base, dim, 'c', rhs_val, None, False)
            s2 = make_write_stmt('x', write_kind, base, dim, 'c', rhs_val, None, True)
            if not s1: return None
            h1 = f'void hw(out {T} x, {T} initv, float4 c) {{ x = initv; {s1} }}'
            call1 = 'hw(v, v, c);'
            h2 = f'void hw2(out {T} x, {T} initv, float4 c) {{ x = initv; {s2} }}'
            call2 = 'hw2(v, v, c);'
        fe, ee = finish_expr('v')
        er = f'op = p; col = {ee};' if stage == 'vp' else ee
        body = wrap_place(place, call1, call2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
        tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
        hdefs = h1 + (' ' + h2 if place == 'if_else' else '')
        a_src = f'{hdefs} {ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {T} v = {init_a}; {body} {tail} }}'

    # --- TARGET 12: helper_inout ---
    elif target == 'helper_inout':
        if use_chained: return None
        s1 = make_write_stmt('x', write_kind, base, dim, 'c', rhs_val, None, False)
        s2 = make_write_stmt('x', write_kind, base, dim, 'c', rhs_val, None, True)
        if not s1: return None
        h1 = f'void hw(inout {T} x, float4 c) {{ {s1} }}'
        h2 = f'void hw2(inout {T} x, float4 c) {{ {s2} }}'
        fe, ee = finish_expr('v')
        er = f'op = p; col = {ee};' if stage == 'vp' else ee
        body = wrap_place(place, 'hw(v, c);', 'hw2(v, c);', 'b.x', er, stage, is_void_out=(stage == 'vp'))
        tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
        hdefs = h1 + (' ' + h2 if place == 'if_else' else '')
        a_src = f'{hdefs} {ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ {T} v = {init_a}; {body} {tail} }}'

    # --- TARGET 13: global_static ---
    elif target == 'global_static':
        s1 = make_write_stmt('g_v', write_kind, base, dim, 'c', rhs_val, 'g_v2' if use_chained else None, False)
        s2 = make_write_stmt('g_v', write_kind, base, dim, 'c', rhs_val, 'g_v2' if use_chained else None, True)
        if not s1: return None
        gdecl = f'static {T} g_v; static {T} g_v2;'
        fe, ee = finish_expr('g_v', 'g_v2')
        if place == 'in_helper':
            hdecl = f'{gdecl} void h(float4 c) {{ {s1} }}'
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{hdecl} {ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out_sig}){fp_ret_sig} {{ g_v = {init_a}; g_v2 = {init_c}; h(c); {tail} }}'
        else:
            er = f'op = p; col = {ee};' if stage == 'vp' else ee
            body = wrap_place(place, s1, s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
            tail = f'op = p; col = {fe};' if stage == 'vp' else f'return {fe};'
            a_src = f'{gdecl} {ret_type} main({vp_pos_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_param}{vp_out_sig}){fp_ret_sig} {{ g_v = {init_a}; g_v2 = {init_c}; {body} {tail} }}'
    else:
        return None

    return {
        'id': f'{stage}__{target}__{write_kind}__{place}__{base}{dim}',
        'stage': stage,
        'target': target,
        'write': write_kind,
        'place': place,
        'type': f'{base}{dim}',
        'base': base,
        'dim': dim,
        'a_src': a_src,
        'b_src': b_src,
        'small': (base == 'fixed'),
        'counts': [0, 1, 3] if place == 'runtime_loop' else [None],
        'nosem_vp': (stage == 'vp' and target in ('out_param_nosem', 'out_struct_nosem')),
        'tol': 2e-3 if base in ('half', 'fixed') else 1e-4,
    }


def gen_special_cases():
    """Generate whole_struct and decl_init (including int/uint/half/fixed/bool/struct) pairs."""
    cases = []

    # 1) whole_struct across targets {local, struct_member, out_struct_member, helper_out, helper_inout, global_static}
    #    and places {straight, if, if_else, unrolled_loop, runtime_loop, after_early_return, in_helper}
    for stage in ('vp', 'fp'):
        vp_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
        vp_out = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''
        fp_ret = ' : COLOR' if stage == 'fp' else ''
        rt = 'void' if stage == 'vp' else 'float4'

        for place in ('straight', 'if', 'if_else', 'unrolled_loop', 'runtime_loop', 'after_early_return', 'in_helper'):
            cnt_p = ', float count : TEXCOORD4' if place == 'runtime_loop' else ''

            # Reference form for whole_struct: start with (a, c), write -> (a + c, c * 0.5) [alt: (c, a * 0.5)]
            # Wait: for unrolled_loop/runtime_loop, make it stateful: (x = x * 0.5 + c, y = y)
            if place in ('unrolled_loop', 'runtime_loop'):
                o_s1 = 'la = la * 0.5 + c; lb = lb * 0.5 + d;'
                o_s2 = o_s1
                a_src_expr = 'S tmp; tmp.x = m.x * 0.5 + c; tmp.y = m.y * 0.5 + d;'
                a_s1 = f'{a_src_expr} m = tmp;'
                a_s2 = a_s1
            else:
                o_s1 = 'la = a + c; lb = c * 0.5;'
                o_s2 = 'la = c; lb = a * 0.5;'
                a_s1 = 'm = src1;'
                a_s2 = 'm = src2;'

            o_er = 'op = p; col = la * b;' if stage == 'vp' else 'la * b'
            o_body = o_s1 if place == 'in_helper' else wrap_place(place, o_s1, o_s2, 'b.x', o_er, stage, is_void_out=(stage == 'vp'))
            o_tail = 'op = p; col = la * lb + la;' if stage == 'vp' else 'return la * lb + la;'
            b_src = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_p}{vp_out}){fp_ret} {{ float4 la = a; float4 lb = c; {o_body} {o_tail} }}'

            sdef = 'struct S { float4 x; float4 y; };'
            src_init = 'S src1; src1.x = a + c; src1.y = c * 0.5; S src2; src2.x = c; src2.y = a * 0.5;'

            # 1a: local whole_struct (D m; m = src;) — hits K1!
            if place == 'in_helper':
                h = f'{sdef} float4 h(float4 a, float4 b, float4 c, float4 d) {{ {src_init} S m; m.x = a; m.y = c; {a_s1} return m.x * m.y + m.x; }}'
                tail = 'op = p; col = h(a, b, c, d);' if stage == 'vp' else 'return h(a, b, c, d);'
                a_src = f'{h} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {tail} }}'
            else:
                er = 'op = p; col = m.x * b;' if stage == 'vp' else 'm.x * b'
                body = wrap_place(place, a_s1, a_s2, 'b.x', er, stage, is_void_out=(stage == 'vp'))
                tail = 'op = p; col = m.x * m.y + m.x;' if stage == 'vp' else 'return m.x * m.y + m.x;'
                a_src = f'{sdef} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cnt_p}{vp_out}){fp_ret} {{ {src_init} S m; m.x = a; m.y = c; {body} {tail} }}'

            cases.append({
                'id': f'{stage}__local__whole_struct__{place}__float4',
                'stage': stage, 'target': 'local', 'write': 'whole_struct', 'place': place,
                'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src, 'b_src': b_src,
                'small': False, 'counts': [0, 1, 3] if place == 'runtime_loop' else [None],
                'nosem_vp': False, 'tol': 1e-4,
            })

            # 1b: local whole_struct via function return `m = makeS(...)` — also K1!
            if place in ('straight', 'if'):
                mk = f'{sdef} S makeS(float4 a, float4 c) {{ S r; r.x = a + c; r.y = c * 0.5; return r; }}'
                body = wrap_place(place, 'm = makeS(a, c);', '', 'b.x', '', stage, is_void_out=(stage == 'vp'))
                tail = 'op = p; col = m.x * m.y + m.x;' if stage == 'vp' else 'return m.x * m.y + m.x;'
                a_src_fn = f'{mk} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ S m; m.x = a; m.y = c; {body} {tail} }}'
                cases.append({
                    'id': f'{stage}__local__whole_struct_fnret__{place}__float4',
                    'stage': stage, 'target': 'local', 'write': 'whole_struct', 'place': place,
                    'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src_fn, 'b_src': b_src,
                    'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
                })

            # 1c: nested_member whole_struct (`outer.k = src;`)
            if place in ('straight', 'if', 'if_else'):
                sdef2 = 'struct S { float4 x; float4 y; }; struct W { S k; };'
                ns1 = 'w.k = src1;'
                ns2 = 'w.k = src2;'
                body = wrap_place(place, ns1, ns2, 'b.x', '', stage, is_void_out=(stage == 'vp'))
                tail = 'op = p; col = w.k.x * w.k.y + w.k.x;' if stage == 'vp' else 'return w.k.x * w.k.y + w.k.x;'
                a_src_n = f'{sdef2} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {src_init} W w; w.k.x = a; w.k.y = c; {body} {tail} }}'
                cases.append({
                    'id': f'{stage}__nested_local__whole_struct__{place}__float4',
                    'stage': stage, 'target': 'nested_local', 'write': 'whole_struct', 'place': place,
                    'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src_n, 'b_src': b_src,
                    'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
                })

            # 1d: out_struct_member whole_struct (`o = src;` on entry out struct — K1!)
            if place in ('straight', 'if'):
                if stage == 'vp':
                    odef = 'struct O { float4 col : COLOR0; };'
                    a_src_o = f'{odef} void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out O o) {{ O s; s.col = a + c; o.col = a; {wrap_place(place, "o = s;", "", "b.x", "", stage, True)} op = p; }}'
                    b_src_o = f'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col : COLOR0) {{ float4 la = a; {wrap_place(place, "la = a + c;", "", "b.x", "", stage, True)} op = p; col = la; }}'
                else:
                    odef = 'struct O { float4 col : COLOR0; };'
                    a_src_o = f'{odef} void main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out O o) {{ O s; s.col = a + c; o.col = a; {wrap_place(place, "o = s;", "", "b.x", "", stage, True)} }}'
                    b_src_o = f'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR {{ float4 la = a; {wrap_place(place, "la = a + c;", "", "b.x", "", stage, False)} return la; }}'
                cases.append({
                    'id': f'{stage}__out_struct_member__whole_struct__{place}__float4',
                    'stage': stage, 'target': 'out_struct_member', 'write': 'whole_struct', 'place': place,
                    'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src_o, 'b_src': b_src_o,
                    'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
                })

            # 1e: global_static whole_struct (`g_m = src;`)
            if place in ('straight', 'if', 'in_helper'):
                if place == 'in_helper':
                    a_src_g = f'{sdef} static S g_m; void h(S s) {{ g_m = s; }} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {src_init} g_m.x = a; g_m.y = c; h(src1); {"op = p; col = g_m.x * g_m.y + g_m.x;" if stage=="vp" else "return g_m.x * g_m.y + g_m.x;"} }}'
                else:
                    body = wrap_place(place, 'g_m = src1;', '', 'b.x', '', stage, is_void_out=(stage == 'vp'))
                    a_src_g = f'{sdef} static S g_m; {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {src_init} g_m.x = a; g_m.y = c; {body} {"op = p; col = g_m.x * g_m.y + g_m.x;" if stage=="vp" else "return g_m.x * g_m.y + g_m.x;"} }}'
                cases.append({
                    'id': f'{stage}__global_static__whole_struct__{place}__float4',
                    'stage': stage, 'target': 'global_static', 'write': 'whole_struct', 'place': place,
                    'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src_g, 'b_src': b_src,
                    'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
                })

            # 1f: helper_out & helper_inout whole_struct
            if place in ('straight', 'if'):
                h_out = f'{sdef} void hset(out S dst, S src) {{ dst = src; }}'
                body_o = wrap_place(place, 'hset(m, src1);', '', 'b.x', '', stage, is_void_out=(stage == 'vp'))
                a_src_ho = f'{h_out} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {src_init} S m; m.x = a; m.y = c; {body_o} {"op = p; col = m.x * m.y + m.x;" if stage=="vp" else "return m.x * m.y + m.x;"} }}'
                cases.append({
                    'id': f'{stage}__helper_out__whole_struct__{place}__float4',
                    'stage': stage, 'target': 'helper_out', 'write': 'whole_struct', 'place': place,
                    'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src_ho, 'b_src': b_src,
                    'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
                })

                h_io = f'{sdef} void hio(inout S dst, S src) {{ dst = src; }}'
                body_io = wrap_place(place, 'hio(m, src1);', '', 'b.x', '', stage, is_void_out=(stage == 'vp'))
                a_src_hio = f'{h_io} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {src_init} S m; m.x = a; m.y = c; {body_io} {"op = p; col = m.x * m.y + m.x;" if stage=="vp" else "return m.x * m.y + m.x;"} }}'
                cases.append({
                    'id': f'{stage}__helper_inout__whole_struct__{place}__float4',
                    'stage': stage, 'target': 'helper_inout', 'write': 'whole_struct', 'place': place,
                    'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_src_hio, 'b_src': b_src,
                    'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
                })

        # 2) decl_init: struct decl_init `S m = src;` (control vs K1),
        #    int decl_init `intN k = a;` (hits K10!), int literal `int k = 2.7;`, int arg/ret,
        #    unsigned int `unsigned int k = -1;` (hits K11!),
        #    half/fixed/bool decl_init across dims 1..4!
        # 2a: struct decl_init
        a_sd = f'struct S {{ float4 x; float4 y; }}; {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ S src; src.x = a + c; src.y = c * 0.5; S m = src; {"op = p; col = m.x * m.y + m.x;" if stage=="vp" else "return m.x * m.y + m.x;"} }}'
        b_sd = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ float4 la = a + c; float4 lb = c * 0.5; {"op = p; col = la * lb + la;" if stage=="vp" else "return la * lb + la;"} }}'
        cases.append({
            'id': f'{stage}__local__decl_init_struct__straight__float4',
            'stage': stage, 'target': 'local', 'write': 'decl_init', 'place': 'straight',
            'type': 'float4', 'base': 'float', 'dim': 4, 'a_src': a_sd, 'b_src': b_sd,
            'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
        })

        # 2b: int decl_init, literal, arg, return (hits K10!)
        for dim in (1, 2, 3, 4):
            Ti = cg_type('int', dim)
            a_expr = f'a{swz(dim)}'
            a_i = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {Ti} k = {a_expr}; {"op = p; col = " + pad_to_f4("k", "int", dim) + ";" if stage=="vp" else "return " + pad_to_f4("k", "int", dim) + ";"} }}'
            tr = trunc_cg_vec('a', dim)
            b_i = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ float{dim if dim>1 else ""} la = {tr}; {"op = p; col = " + pad_to_f4("la", "float", dim) + ";" if stage=="vp" else "return " + pad_to_f4("la", "float", dim) + ";"} }}'
            cases.append({
                'id': f'{stage}__local__decl_init__straight__int{dim}',
                'stage': stage, 'target': 'local', 'write': 'decl_init', 'place': 'straight',
                'type': f'int{dim}', 'base': 'int', 'dim': dim, 'a_src': a_i, 'b_src': b_i,
                'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
            })

        # int literal, helper arg, helper return
        a_lit = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ int k = 2.7; int m = -2.7; {"op = p; col = float4(k, m, a.x, 1.0);" if stage=="vp" else "return float4(k, m, a.x, 1.0);"} }}'
        b_lit = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {"op = p; col = float4(2.0, -2.0, a.x, 1.0);" if stage=="vp" else "return float4(2.0, -2.0, a.x, 1.0);"} }}'
        cases.append({
            'id': f'{stage}__local__decl_init_lit__straight__int1',
            'stage': stage, 'target': 'local', 'write': 'decl_init', 'place': 'straight',
            'type': 'int1', 'base': 'int', 'dim': 1, 'a_src': a_lit, 'b_src': b_lit,
            'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
        })

        a_harg = f'float hf(int k) {{ return float(k); }} int hr(float x) {{ return x; }} {rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ float r1 = hf(a.x); float r2 = float(hr(a.y)); {"op = p; col = float4(r1, r2, 0.0, 1.0);" if stage=="vp" else "return float4(r1, r2, 0.0, 1.0);"} }}'
        b_harg = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ float r1 = {trunc_cg("a.x")}; float r2 = {trunc_cg("a.y")}; {"op = p; col = float4(r1, r2, 0.0, 1.0);" if stage=="vp" else "return float4(r1, r2, 0.0, 1.0);"} }}'
        cases.append({
            'id': f'{stage}__local__decl_init__in_helper__int1',
            'stage': stage, 'target': 'local', 'write': 'decl_init', 'place': 'in_helper',
            'type': 'int1', 'base': 'int', 'dim': 1, 'a_src': a_harg, 'b_src': b_harg,
            'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
        })

        # 2c: unsigned int negative init (hits K11!)
        a_u = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ unsigned int k = -1; float s = (float(k) > 0.0) ? 1.0 : -1.0; {"op = p; col = float4(s, a.y, a.z, 1.0);" if stage=="vp" else "return float4(s, a.y, a.z, 1.0);"} }}'
        b_u = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {"op = p; col = float4(1.0, a.y, a.z, 1.0);" if stage=="vp" else "return float4(1.0, a.y, a.z, 1.0);"} }}'
        cases.append({
            'id': f'{stage}__local__decl_init__straight__uint1',
            'stage': stage, 'target': 'local', 'write': 'decl_init', 'place': 'straight',
            'type': 'uint1', 'base': 'uint', 'dim': 1, 'a_src': a_u, 'b_src': b_u,
            'small': False, 'counts': [None], 'nosem_vp': False, 'tol': 1e-4,
        })

        # 2d: half/fixed/bool decl_init across dims 1..4
        for base in ('half', 'fixed', 'bool'):
            for dim in (1, 2, 3, 4):
                T = cg_type(base, dim)
                init_a = narrow_from_f4('a', base, dim)
                a_t = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {T} k = {init_a}; {"op = p; col = " + pad_to_f4("k", base, dim) + ";" if stage=="vp" else "return " + pad_to_f4("k", base, dim) + ";"} }}'
                if base == 'bool':
                    b_in = 'float4(' + ', '.join(f'(a.{l} > 0.0 ? 1.0 : 0.0)' for l in 'xyzw') + ')'
                    la_ex = f'la{swz(dim)}'
                    b_t = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ float4 la = {b_in}; {"op = p; col = " + pad_to_f4(la_ex, "float", dim) + ";" if stage=="vp" else "return " + pad_to_f4(la_ex, "float", dim) + ";"} }}'
                else:
                    la_ex = f'a{swz(dim)}'
                    b_t = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {"op = p; col = " + pad_to_f4(la_ex, "float", dim) + ";" if stage=="vp" else "return " + pad_to_f4(la_ex, "float", dim) + ";"} }}'
                cases.append({
                    'id': f'{stage}__local__decl_init__straight__{base}{dim}',
                    'stage': stage, 'target': 'local', 'write': 'decl_init', 'place': 'straight',
                    'type': f'{base}{dim}', 'base': base, 'dim': dim, 'a_src': a_t, 'b_src': b_t,
                    'small': (base == 'fixed'), 'counts': [None], 'nosem_vp': False,
                    'tol': 2e-3 if base in ('half', 'fixed') else 1e-4,
                })

    # 3) Extra class-hunting probes beyond K1..K13 (exact int div/mod, pre/post inc expr value,
    #    global static struct, array of structs, struct with array, helper out/inout on
    #    struct-member/array-elem/swizzle/global, ternary on structs, chained whole assign,
    #    local matrix element m[0][3], bool !v)!
    for stage in ('vp', 'fp'):
        vp_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
        vp_out = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''
        fp_ret = ' : COLOR' if stage == 'fp' else ''
        rt = 'void' if stage == 'vp' else 'float4'

        def mk(cid, target, write, place, ty, a_body, b_body, extra_top='', extra_b_top='', cnt=False):
            cp = ', float count : TEXCOORD4' if cnt else ''
            a_s = f'{extra_top}{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cp}{vp_out}){fp_ret} {{ {a_body} }}'
            b_s = f'{extra_b_top}{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{cp}{vp_out}){fp_ret} {{ {b_body} }}'
            cases.append({
                'id': f'{stage}__{cid}',
                'stage': stage, 'target': target, 'write': write, 'place': place,
                'type': ty, 'base': ty.rstrip('1234'), 'dim': int(ty[-1]) if ty[-1].isdigit() else 4,
                'a_src': a_s, 'b_src': b_s, 'small': False,
                'counts': [0, 1, 3] if cnt else [None], 'nosem_vp': False, 'tol': 1e-4,
            })

        def ret(e):
            return f'op = p; col = {e};' if stage == 'vp' else f'return {e};'

        # 3a: Exact-integer int division & modulo (NO float->int conversion!)
        mk('exact_int__div_pos_neg__straight__int1', 'local', 'whole', 'straight', 'int1',
           f'int x = 7; int y = -7; int z = 2; int q1 = x / z; int q2 = y / z; {ret("float4(q1, q2, a.z, 1.0)")}',
           ret('float4(3.0, -3.0, a.z, 1.0)'))
        mk('exact_int__div_vec__straight__int4', 'local', 'whole', 'straight', 'int4',
           f'int4 x = int4(7, -7, 5, -5); int4 z = int4(2, 2, 3, 3); int4 q = x / z; {ret("float4(q)")}',
           ret('float4(3.0, -3.0, 1.0, -1.0)'))
        mk('exact_int__mod_pos_neg__straight__int1', 'local', 'whole', 'straight', 'int1',
           f'int x = 7; int y = -7; int z = 3; int m1 = x % z; int m2 = y % z; {ret("float4(m1, m2, a.z, 1.0)")}',
           ret('float4(1.0, -1.0, a.z, 1.0)'))
        mk('exact_int__mod_dynamic__straight__int1', 'local', 'whole', 'straight', 'int1',
           f'int x = (a.x >= 0.0 ? 7 : -7); int z = 3; int m = x % z; {ret("float4(m, a.y, a.z, 1.0)")}',
           f'float m = (a.x >= 0.0 ? 1.0 : -1.0); {ret("float4(m, a.y, a.z, 1.0)")}')
        mk('exact_int__mod_vec__straight__int4', 'local', 'whole', 'straight', 'int4',
           f'int4 x = int4(7, -7, 5, -5); int4 z = int4(3, 3, 2, 2); int4 m = x % z; {ret("float4(m)")}',
           ret('float4(1.0, -1.0, 1.0, -1.0)'))
        mk('exact_int__div_dynamic__straight__int1', 'local', 'whole', 'straight', 'int1',
           f'int x = (a.x >= 0.0 ? 7 : -7); int z = 2; int q = x / z; {ret("float4(q, a.y, a.z, 1.0)")}',
           f'float q = (a.x >= 0.0 ? 3.0 : -3.0); {ret("float4(q, a.y, a.z, 1.0)")}')

        # 3b: Pre-increment vs post-increment RETURN VALUE on local, struct_member, array_elem, global_static
        mk('postinc_val__local__straight__float4', 'local', 'increment', 'straight', 'float4',
           f'float4 v = a; float oldv = v.w++; {ret("float4(oldv, v.w, v.x, v.y)")}',
           f'float4 v = a; float oldv = v.w; float newv = v.w + 1.0; {ret("float4(oldv, newv, v.x, v.y)")}')
        mk('preinc_val__local__straight__float4', 'local', 'increment', 'straight', 'float4',
           f'float4 v = a; float newv = ++v.w; {ret("float4(newv, v.w, v.x, v.y)")}',
           f'float4 v = a; float newv = v.w + 1.0; {ret("float4(newv, newv, v.x, v.y)")}')
        mk('postdec_val__local__straight__float4', 'local', 'increment', 'straight', 'float4',
           f'float4 v = a; float oldv = v.w--; {ret("float4(oldv, v.w, v.x, v.y)")}',
           f'float4 v = a; float oldv = v.w; float newv = v.w - 1.0; {ret("float4(oldv, newv, v.x, v.y)")}')
        mk('predec_val__local__straight__float4', 'local', 'increment', 'straight', 'float4',
           f'float4 v = a; float newv = --v.w; {ret("float4(newv, v.w, v.x, v.y)")}',
           f'float4 v = a; float newv = v.w - 1.0; {ret("float4(newv, newv, v.x, v.y)")}')
        mk('postinc_val__struct_member__straight__float4', 'struct_member', 'increment', 'straight', 'float4',
           f'S m; m.x = a; float oldv = m.x.w++; {ret("float4(oldv, m.x.w, m.x.x, m.x.y)")}',
           f'float4 v = a; float oldv = v.w; float newv = v.w + 1.0; {ret("float4(oldv, newv, v.x, v.y)")}',
           extra_top='struct S { float4 x; }; ')
        mk('preinc_val__struct_member__straight__float4', 'struct_member', 'increment', 'straight', 'float4',
           f'S m; m.x = a; float newv = ++m.x.w; {ret("float4(newv, m.x.w, m.x.x, m.x.y)")}',
           f'float4 v = a; float newv = v.w + 1.0; {ret("float4(newv, newv, v.x, v.y)")}',
           extra_top='struct S { float4 x; }; ')

        # 3c: Global static struct member (straight, if, if_else, in_helper)
        mk('global_static_struct__one_comp__straight__float4', 'global_static', 'one_comp', 'straight', 'float4',
           f'g.x = a; g.x.w = 0.5; {ret("g.x * b + g.x")}',
           f'float4 la = float4(a.xyz, 0.5); {ret("la * b + la")}',
           extra_top='struct S { float4 x; float4 y; }; static S g; ')
        mk('global_static_struct__one_comp__if__float4', 'global_static', 'one_comp', 'if', 'float4',
           f'g.x = a; if (b.x > 0.0) {{ g.x.w = 0.5; }} {ret("g.x * b + g.x")}',
           f'float4 la = a; if (b.x > 0.0) {{ la = float4(la.xyz, 0.5); }} {ret("la * b + la")}',
           extra_top='struct S { float4 x; float4 y; }; static S g; ')
        mk('global_static_struct__one_comp__in_helper__float4', 'global_static', 'one_comp', 'in_helper', 'float4',
           f'g.x = a; h(); {ret("g.x * b + g.x")}',
           f'float4 la = float4(a.xyz, 0.5); {ret("la * b + la")}',
           extra_top='struct S { float4 x; float4 y; }; static S g; void h() { g.x.w = 0.5; } ')
        mk('global_static_struct__whole__in_helper__float4', 'global_static', 'whole', 'in_helper', 'float4',
           f'g.x = a; h(c); {ret("g.x * b + g.x")}',
           f'{ret("c * b + c")}',
           extra_top='struct S { float4 x; float4 y; }; static S g; void h(float4 v) { g.x = v; } ')
        mk('global_static_array__one_comp__in_helper__float4', 'global_static', 'one_comp', 'in_helper', 'float4',
           f'g[0] = a; g[1] = c; h(); {ret("g[0] * b + g[1]")}',
           f'float4 la = float4(a.xyz, 0.5); {ret("la * b + c")}',
           extra_top='static float4 g[2]; void h() { g[0].w = 0.5; } ')

        # 3d: Array of structs (whole member, one_comp, whole_struct, if)
        mk('struct_array__one_comp__straight__float4', 'array_elem', 'one_comp', 'straight', 'float4',
           f'S arr[2]; arr[0].x = a; arr[1].x = c; arr[0].x.w = 0.5; {ret("arr[0].x * b + arr[1].x")}',
           f'float4 a0 = float4(a.xyz, 0.5); {ret("a0 * b + c")}',
           extra_top='struct S { float4 x; }; ')
        mk('struct_array__one_comp__if__float4', 'array_elem', 'one_comp', 'if', 'float4',
           f'S arr[2]; arr[0].x = a; arr[1].x = c; if (b.x > 0.0) {{ arr[0].x.w = 0.5; }} {ret("arr[0].x * b + arr[1].x")}',
           f'float4 a0 = a; if (b.x > 0.0) {{ a0 = float4(a0.xyz, 0.5); }} {ret("a0 * b + c")}',
           extra_top='struct S { float4 x; }; ')
        mk('struct_array__whole_struct__straight__float4', 'array_elem', 'whole_struct', 'straight', 'float4',
           f'S arr[2]; arr[0].x = a; arr[1].x = c; S s; s.x = a + c; arr[0] = s; {ret("arr[0].x * b + arr[1].x")}',
           f'float4 a0 = a + c; {ret("a0 * b + c")}',
           extra_top='struct S { float4 x; }; ')

        # 3e: Struct containing an array (straight, if)
        mk('struct_with_array__one_comp__straight__float4', 'struct_member', 'one_comp', 'straight', 'float4',
           f'S m; m.arr[0] = a; m.arr[1] = c; m.arr[0].w = 0.5; {ret("m.arr[0] * b + m.arr[1]")}',
           f'float4 a0 = float4(a.xyz, 0.5); {ret("a0 * b + c")}',
           extra_top='struct S { float4 arr[2]; }; ')
        mk('struct_with_array__one_comp__if__float4', 'struct_member', 'one_comp', 'if', 'float4',
           f'S m; m.arr[0] = a; m.arr[1] = c; if (b.x > 0.0) {{ m.arr[0].w = 0.5; }} {ret("m.arr[0] * b + m.arr[1]")}',
           f'float4 a0 = a; if (b.x > 0.0) {{ a0 = float4(a0.xyz, 0.5); }} {ret("a0 * b + c")}',
           extra_top='struct S { float4 arr[2]; }; ')

        # 3f: Helper out / inout called with: swizzle `v.w`, multi-swizzle `v.xy`, struct member `m.x`,
        #     struct member swizzle `m.x.w`, array element `arr[0]`, array elem swizzle `arr[0].w`, global static `g`!
        mk('helper_inout__swizzle1__straight__float4', 'helper_inout', 'one_comp', 'straight', 'float4',
           f'float4 v = a; hw(v.w); {ret("v * b + v")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + la")}',
           extra_top='void hw(inout float x) { x = x + 0.5; } ')
        mk('helper_out__swizzle1__straight__float4', 'helper_out', 'one_comp', 'straight', 'float4',
           f'float4 v = a; hw(v.w); {ret("v * b + v")}',
           f'float4 la = float4(a.xyz, 0.5); {ret("la * b + la")}',
           extra_top='void hw(out float x) { x = 0.5; } ')
        mk('helper_inout__swizzle2__straight__float4', 'helper_inout', 'sev_comp', 'straight', 'float4',
           f'float4 v = a; hw(v.yw, c.xy); {ret("v * b + v")}',
           f'float4 la = float4(a.x, a.y + c.x, a.z, a.w + c.y); {ret("la * b + la")}',
           extra_top='void hw(inout float2 x, float2 d) { x = x + d; } ')
        mk('helper_out__swizzle2__straight__float4', 'helper_out', 'sev_comp', 'straight', 'float4',
           f'float4 v = a; hw(v.yw, c.xy); {ret("v * b + v")}',
           f'float4 la = float4(a.x, c.x, a.z, c.y); {ret("la * b + la")}',
           extra_top='void hw(out float2 x, float2 d) { x = d; } ')
        mk('helper_inout__struct_member__straight__float4', 'helper_inout', 'whole', 'straight', 'float4',
           f'S m; m.x = a; hw(m.x); {ret("m.x * b + m.x")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + la")}',
           extra_top='struct S { float4 x; }; void hw(inout float4 v) { v.w = v.w + 0.5; } ')
        mk('helper_out__struct_member__straight__float4', 'helper_out', 'whole', 'straight', 'float4',
           f'S m; m.x = a; hw(m.x, c); {ret("m.x * b + m.x")}',
           f'float4 la = c; {ret("la * b + la")}',
           extra_top='struct S { float4 x; }; void hw(out float4 v, float4 src) { v = src; } ')
        mk('helper_inout__struct_member_swz__straight__float4', 'helper_inout', 'one_comp', 'straight', 'float4',
           f'S m; m.x = a; hw(m.x.w); {ret("m.x * b + m.x")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + la")}',
           extra_top='struct S { float4 x; }; void hw(inout float v) { v = v + 0.5; } ')
        mk('helper_inout__array_elem__straight__float4', 'helper_inout', 'whole', 'straight', 'float4',
           f'float4 arr[2]; arr[0] = a; arr[1] = c; hw(arr[0]); {ret("arr[0] * b + arr[1]")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + c")}',
           extra_top='void hw(inout float4 v) { v.w = v.w + 0.5; } ')
        mk('helper_out__array_elem__straight__float4', 'helper_out', 'whole', 'straight', 'float4',
           f'float4 arr[2]; arr[0] = a; arr[1] = c; hw(arr[0], d); {ret("arr[0] * b + arr[1]")}',
           f'{ret("d * b + c")}',
           extra_top='void hw(out float4 v, float4 src) { v = src; } ')
        mk('helper_inout__array_elem_swz__straight__float4', 'helper_inout', 'one_comp', 'straight', 'float4',
           f'float4 arr[2]; arr[0] = a; arr[1] = c; hw(arr[0].w); {ret("arr[0] * b + arr[1]")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + c")}',
           extra_top='void hw(inout float v) { v = v + 0.5; } ')
        mk('helper_inout__global_static__straight__float4', 'helper_inout', 'whole', 'straight', 'float4',
           f'g = a; hw(g); {ret("g * b + g")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + la")}',
           extra_top='static float4 g; void hw(inout float4 v) { v.w = v.w + 0.5; } ')
        mk('helper_inout__global_static_swz__straight__float4', 'helper_inout', 'one_comp', 'straight', 'float4',
           f'g = a; hw(g.w); {ret("g * b + g")}',
           f'float4 la = float4(a.xyz, a.w + 0.5); {ret("la * b + la")}',
           extra_top='static float4 g; void hw(inout float v) { v = v + 0.5; } ')

        # 3g: Ternary on structs (`S m = (b.x > 0) ? s1 : s2;`) & chained whole assign `v1 = v2 = c;`
        mk('ternary_struct__decl_init__straight__float4', 'local', 'decl_init', 'straight', 'float4',
           f'S s1; s1.x = a; s1.y = c; S s2; s2.x = c; s2.y = a; S m = (b.x > 0.0) ? s1 : s2; {ret("m.x * m.y + m.x")}',
           f'float4 x = (b.x > 0.0) ? a : c; float4 y = (b.x > 0.0) ? c : a; {ret("x * y + x")}',
           extra_top='struct S { float4 x; float4 y; }; ')
        mk('chained_whole_vec__local__straight__float4', 'local', 'chained', 'straight', 'float4',
           f'float4 v1 = a; float4 v2 = d; v1 = v2 = c; {ret("v1 * b + v2")}',
           ret('c * b + c'))
        mk('chained_whole_struct__local__straight__float4', 'local', 'chained', 'straight', 'float4',
           f'S s; s.x = c; s.y = d; S m1; m1.x = a; m1.y = b; S m2; m2.x = b; m2.y = a; m1 = m2 = s; {ret("m1.x * m2.y + m1.y")}',
           ret('c * d + d'),
           extra_top='struct S { float4 x; float4 y; }; ')

        # 3h: Local matrix element write m[0][3] = 0.5 & m[0][3] += 0.25 & m[0][3]++
        mk('matrix_elem__local__straight__float4', 'matrix_row', 'one_comp', 'straight', 'float4',
           f'float4x4 m = float4x4(a, c, b, d); m[0][3] = 0.5; {ret("m[0] * b + m[1]")}',
           f'float4 r0 = float4(a.xyz, 0.5); {ret("r0 * b + c")}')
        mk('matrix_elem__local__if__float4', 'matrix_row', 'one_comp', 'if', 'float4',
           f'float4x4 m = float4x4(a, c, b, d); if (b.x > 0.0) {{ m[0][3] = 0.5; }} {ret("m[0] * b + m[1]")}',
           f'float4 r0 = a; if (b.x > 0.0) {{ r0 = float4(r0.xyz, 0.5); }} {ret("r0 * b + c")}')
        mk('matrix_elem__compound__straight__float4', 'matrix_row', 'compound', 'straight', 'float4',
           f'float4x4 m = float4x4(a, c, b, d); m[0][3] += 0.25; {ret("m[0] * b + m[1]")}',
           f'float4 r0 = float4(a.xyz, a.w + 0.25); {ret("r0 * b + c")}')

        # 3i: Bool logical negation `!v` and bool ternary on vector
        mk('bool_negate__local__straight__bool4', 'local', 'whole', 'straight', 'bool4',
           f'bool4 v = (a > float4(0,0,0,0)); v = !v; {ret("float4(v) * b + float4(v)")}',
           f'float4 la = float4(a.x > 0.0 ? 0.0 : 1.0, a.y > 0.0 ? 0.0 : 1.0, a.z > 0.0 ? 0.0 : 1.0, a.w > 0.0 ? 0.0 : 1.0); {ret("la * b + la")}')

    return cases


def build_all_cases(smoke=False):
    cases = []
    seen_ids = set()

    def push(c):
        if c and c['id'] not in seen_ids:
            seen_ids.add(c['id'])
            cases.append(c)

    # Special cases first (whole_struct, decl_init, K1/K10/K11)
    for c in gen_special_cases():
        push(c)

    # Slice 1: Full TARGET x WRITE x PLACE x PROFILE on float4 (plus float1 for scalar coverage)
    targets_s1 = [
        'local', 'struct_member', 'nested_local', 'nested_input_copy',
        'input_param', 'input_struct',
        'out_param', 'out_param_nosem', 'out_struct_member', 'out_struct_multi', 'out_struct_nosem',
        'array_elem', 'matrix_row', 'matrix_input_row',
        'helper_out', 'helper_inout', 'global_static',
    ]
    writes_s1 = ['whole', 'one_comp', 'sev_comp', 'two_sel', 'compound', 'increment', 'chained']
    places_s1 = ['straight', 'if', 'if_else', 'unrolled_loop', 'runtime_loop', 'after_early_return', 'in_helper']

    for stage in ('vp', 'fp'):
        for target in targets_s1:
            for write in writes_s1:
                for place in places_s1:
                    push(gen_standard_case(stage, target, write, place, 'float', 4))

    # Slice 2: Full TYPE (float, half, fixed, int, bool) x DIM (1..4) x key TARGETS x WRITES x PLACES x PROFILE
    targets_s2 = ['local', 'struct_member', 'input_struct', 'array_elem', 'helper_inout', 'global_static']
    writes_s2 = ['whole', 'one_comp', 'sev_comp', 'two_sel', 'compound', 'increment']
    places_s2 = ['straight', 'if', 'if_else', 'unrolled_loop', 'runtime_loop', 'in_helper']

    for stage in ('vp', 'fp'):
        for base in ('float', 'half', 'fixed', 'int', 'bool'):
            for dim in (1, 2, 3, 4):
                if base == 'float' and dim == 4:
                    continue  # already fully covered in Slice 1
                for target in targets_s2:
                    for write in writes_s2:
                        # Keep matrix bounded (~4000 pairs total): all writes on straight/if,
                        # core writes on if_else/loops/in_helper
                        for place in places_s2:
                            if place not in ('straight', 'if') and write not in ('whole', 'one_comp', 'compound'):
                                continue
                            if target in ('array_elem', 'global_static') and place in ('if_else', 'unrolled_loop'):
                                continue
                            push(gen_standard_case(stage, target, write, place, base, dim))

    if smoke:
        # Take a balanced sample of ~80 cases covering every known fault + every target/type
        return cases[:80]
    return cases


def compile_src(cc_path, work_dir, name, profile, src):
    sf = work_dir / f'{name}.cg'
    bf = work_dir / f'{name}.bin'
    sf.write_text(src, encoding='utf-8')
    if bf.exists():
        bf.unlink()
    try:
        p = subprocess.run(
            [str(cc_path), '-p', profile, '-O1', '--emit-container', str(bf), str(sf)],
            capture_output=True, text=True, timeout=20,
            **_SUBPROC_KW,
        )
    except subprocess.TimeoutExpired:
        return ('CRASH', -999, 'timeout', None)
    if p.returncode != 0:
        msg = (p.stderr or p.stdout or '').strip().replace('\n', ' | ')
        kind = 'CRASH' if (p.returncode < 0 or p.returncode > 127) else 'REFUSED'
        return (kind, p.returncode, msg[:300], None)
    if not bf.is_file() or bf.stat().st_size == 0:
        return ('CRASH', 0, 'empty output with rc=0', None)
    return ('OK', 0, '', bf.read_bytes())


def close4(a, b, tol):
    if a is None or b is None or len(a) != 4 or len(b) != 4:
        return False
    for x, y in zip(a, b):
        if x is None or y is None or math.isnan(x) or math.isnan(y):
            return False
        if abs(x - y) > tol * max(1.0, abs(y)):
            return False
    return True


def eval_vp_all(blob, a, b, c, d, cnt):
    inp = {0: [0.5, -0.5, 0.25, 1.0], 8: list(a), 9: list(b), 10: list(c), 11: list(d)}
    if cnt is not None:
        inp[12] = [float(cnt), 0.0, 0.0, 1.0]
    return evaluate_vp(blob, {}, inputs=inp, binary32=True, predication=True, branches=True, indexed_constants=True)


def eval_fp_one(blob, a, b, c, d, cnt):
    inp = {'TEX0': list(a), 'TEX1': list(b), 'TEX2': list(c), 'TEX3': list(d)}
    if cnt is not None:
        inp['TEX4'] = [float(cnt), 0.0, 0.0, 1.0]
    return fp_eval.evaluate(blob, inp, zero_temps=True)


def run_batch(args):
    batch_id, cc_path, batch = args
    lower_priority()
    out = []
    b_cache = {}
    with tempfile.TemporaryDirectory(prefix=f'ps3probe-{batch_id}-') as td:
        wdir = Path(td)
        for case in batch:
            cid = case['id']
            stage = case['stage']
            prof = 'sce_vp_rsx' if stage == 'vp' else 'sce_fp_rsx'
            b_key = (prof, case['b_src'])
            if b_key not in b_cache:
                b_cache[b_key] = compile_src(cc_path, wdir, f'b_{len(b_cache)}', prof, case['b_src'])
            rb = b_cache[b_key]
            ra = compile_src(cc_path, wdir, 'a', prof, case['a_src'])

            rec = {
                'id': cid,
                'stage': stage,
                'target': case['target'],
                'write': case['write'],
                'place': case['place'],
                'type': case['type'],
                'a_src': case['a_src'],
                'b_src': case['b_src'],
            }

            if ra[0] == 'CRASH':
                rec['status'] = 'crash'
                rec['detail'] = f'rc={ra[1]} {ra[2]}'
                out.append(rec)
                continue
            if rb[0] == 'CRASH':
                rec['status'] = 'oracle_crash'
                rec['detail'] = f'rc={rb[1]} {rb[2]}'
                out.append(rec)
                continue
            if ra[0] != 'OK':
                rec['status'] = 'refused'
                rec['detail'] = ra[2]
                out.append(rec)
                continue
            if rb[0] != 'OK':
                rec['status'] = 'oracle_refused'
                rec['detail'] = rb[2]
                out.append(rec)
                continue

            # Both compiled OK: evaluate across all vectors and counts!
            vecs = SMALL_VECS if case['small'] else STD_VECS
            tol = case['tol']
            verdict = 'same'
            detail = ''
            for a, b, c, d in vecs:
                for cnt in case['counts']:
                    try:
                        if stage == 'vp':
                            outs_b = eval_vp_all(rb[3], a, b, c, d, cnt)
                            vb = outs_b.get(1)
                        else:
                            vb = eval_fp_one(rb[3], a, b, c, d, cnt)
                    except Exception as exc:
                        verdict = 'oracle_unmodelled'
                        detail = f'{type(exc).__name__}: {exc}'
                        break

                    try:
                        if stage == 'vp':
                            outs_a = eval_vp_all(ra[3], a, b, c, d, cnt)
                            if case['nosem_vp']:
                                # Check if ANY non-POSITION output slot matches vb
                                non_pos = {k: v for k, v in outs_a.items() if k != 0}
                                if not non_pos:
                                    verdict = 'WRONG'
                                    detail = f'VP unsemantic output never written (only slots {sorted(outs_a.keys())}; want {vb})'
                                    break
                                if not any(close4(v, vb, tol) for v in non_pos.values()):
                                    verdict = 'WRONG'
                                    detail = f'VP unsemantic outputs {non_pos} none match want={vb}'
                                    break
                                continue
                            va = outs_a.get(1)
                            if va is None:
                                verdict = 'WRONG'
                                detail = f'COLOR0 never written (only slots {sorted(outs_a.keys())}; want {vb})'
                                break
                        else:
                            va = eval_fp_one(ra[3], a, b, c, d, cnt)
                    except Exception as exc:
                        msg = str(exc)
                        if 'read before it was written' in msg or 'never written' in msg:
                            verdict = 'WRONG'
                            detail = f'unwritten output/register: {msg} (want {vb})'
                        else:
                            verdict = 'unmodelled'
                            detail = f'{type(exc).__name__}: {msg}'
                        break

                    if not close4(va, vb, tol):
                        verdict = 'WRONG'
                        detail = f'a={a} b={b} c={c} cnt={cnt}: got={va} want={vb}'
                        break
                if verdict != 'same':
                    break

            rec['status'] = verdict
            rec['detail'] = detail
            out.append(rec)
    return out


def classify_known(r):
    """Match a WRONG/crash record against the 13 known entries in known_faults.json."""
    st, tg, wr, pl, ty = r['stage'], r['target'], r['write'], r['place'], r['type']
    dt = r.get('detail', '')
    # K1: whole struct assign to already-declared variable or out parameter
    if wr == 'whole_struct':
        return 'K1_whole_struct_assign'
    # K12: double component selection (`v.xy.x = ...`)
    if wr == 'two_sel':
        return 'K12_double_swizzle_write'
    # K10: uncast float -> int keeps fraction (exclude exact_int_* tests!)
    if ty.startswith('int') and '__exact_int__' not in r['id']:
        return 'K10_uncast_float_to_int'
    # K11: unsigned int negative init stays negative
    if ty.startswith('uint'):
        return 'K11_unsigned_int_negative'
    # K8: VP out param / out struct member without semantic never written
    if st == 'vp' and tg in ('out_param_nosem', 'out_struct_nosem'):
        return 'K8_vp_out_without_semantic'
    # K9: FP multiple unsemantic outputs collide on COLOR0
    if st == 'fp' and tg == 'out_param_nosem':
        return 'K9_fp_unsemantic_outputs_collide'
    # K6: FP out struct dropped when shader has another output
    if st == 'fp' and tg == 'out_struct_multi':
        return 'K6_fp_out_struct_with_other_output'
    # K7: FP matrix member in input struct read wrong
    if st == 'fp' and tg == 'matrix_input_row':
        return 'K7_fp_input_struct_matrix'
    # K4: VP out struct member written only by components lost
    if st == 'vp' and tg == 'out_struct_member' and wr in ('one_comp', 'sev_comp') and pl == 'straight':
        return 'K4_vp_out_struct_component_only'
    # K5: VP out struct member assigned inside if loses yzw
    if st == 'vp' and tg == 'out_struct_member' and pl in ('if', 'if_else'):
        return 'K5_vp_out_struct_in_if'
    # K3: component write in local copy of nested input struct lost
    if tg == 'nested_input_copy':
        return 'K3_nested_input_struct_local_copy'
    # K2: component write to struct entry input lost
    if tg == 'input_struct' and wr in ('one_comp', 'sev_comp', 'compound', 'increment', 'chained'):
        return 'K2_struct_input_component_write'
    return None
