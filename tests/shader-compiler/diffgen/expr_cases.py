"""Differential shader expression and read test generator (Half 2).

Crosses SOURCE x OPERATION x USE x TYPE (float, half, fixed, int, bool; dims 1..4)
x PROFILE (vp, fp). Form A uses the construct; Form B writes out the same
calculation using scalar float arithmetic, cross-checked against exact Python
reference math so oracle bugs cannot be misreported as compiler faults.
"""
import math
from pathlib import Path
import subprocess
import sys
import tempfile

_HERE = Path(__file__).resolve().parent
_SHADER_TEST_DIR = _HERE.parent
for _p in (str(_SHADER_TEST_DIR), str(_HERE)):
    if _p not in sys.path:
        sys.path.insert(0, _p)
import fp_eval  # noqa: E402
from fp_eval_ext import evaluate_fp  # noqa: E402
from vp_pow_vector_check import evaluate as evaluate_vp  # noqa: E402

CREATE_BELOW_NORMAL = 0x00004000 if sys.platform == "win32" else 0
_SUBPROC_KW = {"creationflags": CREATE_BELOW_NORMAL} if sys.platform == "win32" else {}

# Explicit tolerances per type:
# - float: 1e-4 (5e-4 for div/normalize RCP/RSQ)
# - half:  5e-3 (IEEE binary16 ULP 2^-10 ~= 9.77e-4, plus multi-op rounding)
# - fixed: 5e-3 (NV40 fx12 step 1/1024 ~= 9.77e-4; inputs kept inside [-0.75, 0.75])
# - int/bool: 1e-4 (exact)
TYPE_TOL = {
    'float': 1e-4,
    'half': 5e-3,
    'fixed': 5e-3,
    'int': 1e-4,
    'bool': 1e-4,
}

# Vectors: include negative, fractional (multiples of 1/16), zero, non-zero divisors (b has no zeros!)
# Format: (a, b, c, d) where:
#   a: primary operand (contains 0.0, negative, fractional, positive)
#   b: secondary operand (non-zero in all lanes so safe divisor / non-zero cross/normalize!)
#   c: tertiary operand (c.x flips sign across vectors for cond; c.y in [0, 1] for lerp; c.z in {0,1,2,3} for runtime index!)
#   d: extra operand (distinct values)
STD_VECS = [
    ([ 0.0,  -1.25,  0.75,  1.5 ], [ 0.5,  -0.5,   1.0,  -2.0 ], [ 0.5,  0.25, 0.0,  0.5 ], [ 0.25, -0.5,  0.75,  1.0 ]),
    ([-1.75,  0.0,   2.25, -0.5 ], [-1.0,   2.0,  -0.5,   0.5 ], [-0.5,  0.75, 1.0, -0.25], [-0.5,   0.25, 1.0,  -0.75]),
    ([ 1.25,  0.5,  -0.75,  0.0 ], [ 2.0,   0.5,  -1.0,   1.0 ], [ 0.25, 0.5,  2.0,  0.75], [ 0.75,  1.0, -0.25,  0.5 ]),
    ([-0.5,  -0.25,  0.0,  -1.25], [-0.5,  -1.0,   2.0,  -0.5 ], [-0.25, 0.0,  3.0, -0.5 ], [-0.25, -0.75, 0.5,   0.25]),
]

# Small vectors for fixed (fx12 [-2, 2)): stay well inside [-1.75, 1.75] through all ops; b non-zero >= 0.5
SMALL_VECS = [
    ([ 0.0,  -0.5,   0.25,  0.5 ], [ 0.5,  -0.5,   0.75, -0.75], [ 0.5,  0.25, 0.0,  0.25], [ 0.25, -0.25, 0.5,   0.25]),
    ([-0.5,   0.0,   0.5,  -0.25], [-0.75,  0.5,  -0.5,   0.75], [-0.5,  0.75, 1.0, -0.25], [-0.25,  0.25, 0.25, -0.5 ]),
    ([ 0.25,  0.5,  -0.25,  0.0 ], [ 0.75,  0.5,  -0.75,  0.5 ], [ 0.25, 0.5,  2.0,  0.5 ], [ 0.5,   0.25,-0.25,  0.25]),
]

# Exact integer vectors for int ops (so K10 uncast float->int does not mask int expression bugs!)
INT_VECS = [
    ([ 0.0, -3.0,  2.0,  5.0], [ 2.0, -2.0,  3.0, -2.0], [ 1.0,  0.0,  0.0,  1.0], [ 1.0, -1.0,  2.0,  3.0]),
    ([-7.0,  0.0,  4.0, -1.0], [-2.0,  3.0, -2.0,  2.0], [-1.0,  1.0,  1.0, -1.0], [-2.0,  1.0,  3.0, -1.0]),
    ([ 7.0,  3.0, -5.0,  0.0], [ 3.0,  2.0, -3.0,  2.0], [ 2.0,  0.0,  2.0,  2.0], [ 2.0,  3.0, -1.0,  1.0]),
]

# Fixed constant LUT for static const array & as_index
LUT4 = [
    [ 0.25, -0.5,   0.75,  1.0 ],
    [-0.5,   0.75, -0.25,  0.5 ],
    [ 0.75,  0.25,  0.5,  -0.75],
    [-0.25, -0.75,  1.0,   0.25],
]

# Matrix rows for local/uniform/input 4x4 matrices (invertible, fractional, negative, zero entries)
MAT_M = [
    [ 0.5,  -0.25,  0.75,  0.0 ],
    [-0.25,  0.5,   0.0,   0.25],
    [ 0.25,  0.0,  -0.5,   0.5 ],
    [ 0.0,   0.25,  0.25, -0.5 ],
]
MAT_N = [
    [ 0.25,  0.5,   0.0,  -0.25],
    [ 0.0,  -0.25,  0.5,   0.25],
    [-0.5,   0.25,  0.25,  0.0 ],
    [ 0.5,   0.0,  -0.25,  0.5 ],
]


def lower_priority():
    if sys.platform == 'win32':
        try:
            import ctypes
            ctypes.windll.kernel32.SetPriorityClass(
                ctypes.windll.kernel32.GetCurrentProcess(), CREATE_BELOW_NORMAL
            )
        except Exception:
            pass


def cg_type(base, dim):
    return base if dim == 1 else f'{base}{dim}'


def swz(dim):
    return ['', '.x', '.xy', '.xyz', ''][dim]


def pad_to_f4(expr, base, dim):
    if base != 'float':
        expr = f'{cg_type("float", dim)}({expr})'
    if dim == 4:
        return expr
    if dim == 3:
        return f'float4({expr}, 0.5)'
    if dim == 2:
        return f'float4({expr}, 0.5, -0.25)'
    return f'float4({expr}, ({expr}) + 0.5, ({expr}) * 0.5, 0.25)'


def narrow_expr(expr4, base, dim):
    s = f'({expr4}){swz(dim)}' if dim < 4 else expr4
    if base == 'float':
        return s
    if base == 'bool':
        z = '0.0' if dim == 1 else f'float{dim}(' + ','.join(['0.0'] * dim) + ')'
        return f'({s} > {z})'
    if base in ('half', 'fixed'):
        return f'{cg_type(base, dim)}({s})'
    if base == 'int':
        return f'{cg_type("int", dim)}({s})' if False else s  # VP refuses (int) cast; INT_VECS has exact ints!
    raise ValueError(base)


def py_f_to_type(v, base, dim):
    v = list(v[:dim])
    if base == 'bool':
        return [1.0 if x > 0.0 else 0.0 for x in v]
    if base == 'int':
        return [float(int(x)) for x in v]
    return v


def py_pad4(v, dim):
    if dim == 4:
        return list(v)
    if dim == 3:
        return [v[0], v[1], v[2], 0.5]
    if dim == 2:
        return [v[0], v[1], 0.5, -0.25]
    return [v[0], v[0] + 0.5, v[0] * 0.5, 0.25]


def scalar_f4_builder(var_prefix, exprs4):
    """Build scalar-only Form B statements computing rx, ry, rz, rw as individual floats."""
    return (
        f'float {var_prefix}x = {exprs4[0]}; '
        f'float {var_prefix}y = {exprs4[1]}; '
        f'float {var_prefix}z = {exprs4[2]}; '
        f'float {var_prefix}w = {exprs4[3]};'
    )


def build_op_formA_and_scalarB(op, x_expr, y_expr, c_expr, d_expr, base, dim, sx_lanes, sy_lanes, sc_lanes):
    """Return (formA_expr, formA_out_dim, formA_out_base, scalarB_4exprs, py_eval_fn, extra_tol) or None.

    sx_lanes, sy_lanes, sc_lanes are 4-element lists of scalar float Cg expressions for Form B
    (e.g. ['a.x', 'a.y', 'a.z', 'a.w']).
    """
    lanes = 'xyzw'
    # Helper to pad a dim-element scalar list to 4 scalar float expressions (matching pad_to_f4)
    def pad_s4(sl, odim):
        if odim == 4:
            return sl[:4]
        if odim == 3:
            return [sl[0], sl[1], sl[2], '0.5']
        if odim == 2:
            return [sl[0], sl[1], '0.5', '-0.25']
        return [sl[0], f'(({sl[0]}) + 0.5)', f'(({sl[0]}) * 0.5)', '0.25']

    def b_val(s):
        return f'(({s}) > 0.0 ? 1.0 : 0.0)'

    if base == 'bool':
        sx = [b_val(s) for s in sx_lanes]
        sy = [b_val(s) for s in sy_lanes]
    else:
        sx = list(sx_lanes)
        sy = list(sy_lanes)
    sc = list(sc_lanes)

    # Boolean-only ops
    if op == 'logic':
        if base != 'bool':
            return None
        if dim == 1:
            a_ex = f'(({x_expr} && {y_expr}) || (!{x_expr} && {y_expr}))'
            b_0 = f'(((({sx[0]} > 0.5) && ({sy[0]} > 0.5)) || ((({sx[0]} < 0.5) && ({sy[0]} > 0.5)))) ? 1.0 : 0.0)'
            def pf(xv, yv, cv, dv):
                bx, by = xv[0] > 0.0, yv[0] > 0.0
                r = 1.0 if ((bx and by) or ((not bx) and by)) else 0.0
                return py_pad4([r], 1)
            return (a_ex, 1, 'bool', pad_s4([b_0], 1), pf, 0.0)
        else:
            # Test vector &&, ||, !, any, all!
            a_ex = f'float4(any({x_expr}) ? 1.0 : 0.0, all({x_expr}) ? 1.0 : 0.0, any({x_expr} && {y_expr}) ? 1.0 : 0.0, any(!{x_expr} || {y_expr}) ? 1.0 : 0.0)'
            any_x = ' || '.join(f'({sx[i]} > 0.5)' for i in range(dim))
            all_x = ' && '.join(f'({sx[i]} > 0.5)' for i in range(dim))
            any_and = ' || '.join(f'(({sx[i]} > 0.5) && ({sy[i]} > 0.5))' for i in range(dim))
            any_nor = ' || '.join(f'(({sx[i]} < 0.5) || ({sy[i]} > 0.5))' for i in range(dim))
            b4 = [f'(({any_x}) ? 1.0 : 0.0)', f'(({all_x}) ? 1.0 : 0.0)',
                  f'(({any_and}) ? 1.0 : 0.0)', f'(({any_nor}) ? 1.0 : 0.0)']
            def pf(xv, yv, cv, dv):
                bx = [xv[i] > 0.0 for i in range(dim)]
                by = [yv[i] > 0.0 for i in range(dim)]
                return [
                    1.0 if any(bx) else 0.0,
                    1.0 if all(bx) else 0.0,
                    1.0 if any(u and v for u, v in zip(bx, by)) else 0.0,
                    1.0 if any((not u) or v for u, v in zip(bx, by)) else 0.0,
                ]
            return (a_ex, 4, 'float', b4, pf, 0.0)

    if base == 'bool' and op not in ('ternary_scalar', 'ternary_vec', 'swizzle_rep', 'constructors', 'casts', 'compare'):
        return None

    if op == 'add':
        return (f'({x_expr} + {y_expr})', dim, base,
                pad_s4([f'({sx[i]} + {sy[i]})' for i in range(dim)], dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] + yv[i] for i in range(dim)], dim), 0.0)

    if op == 'mul_op':
        return (f'({x_expr} * {y_expr})', dim, base,
                pad_s4([f'({sx[i]} * {sy[i]})' for i in range(dim)], dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] * yv[i] for i in range(dim)], dim), 0.0)

    if op == 'div':
        if base == 'fixed':
            return None  # x/y with y=0.5 can exceed [-2,2) in fx12
        if base == 'int':
            # C/Cg truncating integer division
            b_sl = [f'(({sx[i]} / {sy[i]}) >= 0.0 ? floor({sx[i]} / {sy[i]}) : -floor(-({sx[i]} / {sy[i]})))' for i in range(dim)]
            return (f'({x_expr} / {y_expr})', dim, base, pad_s4(b_sl, dim),
                    lambda xv, yv, cv, dv: py_pad4([float(int(xv[i] / yv[i])) for i in range(dim)], dim), 4e-4)
        return (f'({x_expr} / {y_expr})', dim, base,
                pad_s4([f'({sx[i]} / {sy[i]})' for i in range(dim)], dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] / yv[i] for i in range(dim)], dim), 4e-4)

    if op == 'mod':
        if base != 'int':
            return None  # Cg % is integer modulo (float % is not standard Cg; test int % int)
        # Positive non-zero divisor abs(y) (avoid negative divisor ambiguity; test negative dividend!)
        if dim == 1:
            a_ex = f'({x_expr} % (({y_expr} >= 0) ? {y_expr} : -{y_expr}))'
        else:
            a_ex = f'({x_expr} % {cg_type("int", dim)}(abs({y_expr})))'
        # C/Cg truncating remainder: x - trunc(x / ay) * ay
        b_sl = []
        for i in range(dim):
            ay = f'({sy[i]} >= 0.0 ? {sy[i]} : -({sy[i]}))'
            q = f'(({sx[i]} / {ay}) >= 0.0 ? floor({sx[i]} / {ay}) : -floor(-({sx[i]} / {ay})))'
            b_sl.append(f'({sx[i]} - ({q}) * ({ay}))')
        def pf(xv, yv, cv, dv):
            out = []
            for i in range(dim):
                xi, yi = int(xv[i]), abs(int(yv[i]))
                q = int(xi / yi)  # truncates toward zero in Python
                out.append(float(xi - q * yi))
            return py_pad4(out, dim)
        return (a_ex, dim, 'int', pad_s4(b_sl, dim), pf, 0.0)

    if op == 'compare':
        if base == 'bool':
            # == and != on bool
            a_ex = f'({x_expr} == {y_expr})'
            b_sl = [f'((({sx[i]} > 0.5) == ({sy[i]} > 0.5)) ? 1.0 : 0.0)' for i in range(dim)]
            return (a_ex, dim, 'bool', pad_s4(b_sl, dim),
                    lambda xv, yv, cv, dv: py_pad4([1.0 if ((xv[i]>0)==(yv[i]>0)) else 0.0 for i in range(dim)], dim), 0.0)
        # Combine all 6 comparison ops (<, <=, >, >=, ==, !=) across lanes!
        if dim == 1:
            a_ex = f'float4(({x_expr} < {y_expr}) ? 1.0 : 0.0, ({x_expr} <= {y_expr}) ? 1.0 : 0.0, ({x_expr} > {y_expr}) ? 1.0 : 0.0, ({x_expr} != {y_expr}) ? 1.0 : 0.0)'
            b4 = [f'(({sx[0]} < {sy[0]}) ? 1.0 : 0.0)', f'(({sx[0]} <= {sy[0]}) ? 1.0 : 0.0)',
                  f'(({sx[0]} > {sy[0]}) ? 1.0 : 0.0)', f'(({sx[0]} != {sy[0]}) ? 1.0 : 0.0)']
            return (a_ex, 4, 'float', b4,
                    lambda xv, yv, cv, dv: [1.0 if xv[0] < yv[0] else 0.0, 1.0 if xv[0] <= yv[0] else 0.0,
                                            1.0 if xv[0] > yv[0] else 0.0, 1.0 if xv[0] != yv[0] else 0.0], 0.0)
        else:
            # Vector compare returns boolN: test <= and == and >
            a_ex = f'({cg_type("float", dim)}({x_expr} < {y_expr}) + {cg_type("float", dim)}({x_expr} == {y_expr}) * 2.0)'
            b_sl = [f'(({sx[i]} < {sy[i]} ? 1.0 : 0.0) + ({sx[i]} == {sy[i]} ? 2.0 : 0.0))' for i in range(dim)]
            return (a_ex, dim, 'float', pad_s4(b_sl, dim),
                    lambda xv, yv, cv, dv: py_pad4([(1.0 if xv[i] < yv[i] else 0.0) + (2.0 if xv[i] == yv[i] else 0.0) for i in range(dim)], dim), 0.0)

    if op == 'ternary_scalar':
        a_ex = f'(({c_expr}.x > 0.0) ? {x_expr} : {y_expr})'
        b_sl = [f'(({sc[0]} > 0.0) ? {sx[i]} : {sy[i]})' for i in range(dim)]
        return (a_ex, dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] if cv[0] > 0.0 else yv[i] for i in range(dim)], dim), 0.0)

    if op == 'ternary_vec':
        if dim == 1:
            return None
        if base == 'bool':
            a_ex = f'({x_expr} ? {y_expr} : !{y_expr})'
            b_sl = [f'(({sx[i]} > 0.5) ? {sy[i]} : (1.0 - {sy[i]}))' for i in range(dim)]
            return (a_ex, dim, 'bool', pad_s4(b_sl, dim),
                    lambda xv, yv, cv, dv: py_pad4([yv[i] if xv[i] > 0.0 else (1.0 - yv[i]) for i in range(dim)], dim), 0.0)
        a_ex = f'(({x_expr} > {y_expr}) ? {x_expr} : {y_expr})'
        b_sl = [f'(({sx[i]} > {sy[i]}) ? {sx[i]} : {sy[i]})' for i in range(dim)]
        return (a_ex, dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] if xv[i] > yv[i] else yv[i] for i in range(dim)], dim), 0.0)

    if op == 'min':
        return (f'min({x_expr}, {y_expr})', dim, base,
                pad_s4([f'(({sx[i]} < {sy[i]}) ? {sx[i]} : {sy[i]})' for i in range(dim)], dim),
                lambda xv, yv, cv, dv: py_pad4([min(xv[i], yv[i]) for i in range(dim)], dim), 0.0)

    if op == 'max':
        return (f'max({x_expr}, {y_expr})', dim, base,
                pad_s4([f'(({sx[i]} > {sy[i]}) ? {sx[i]} : {sy[i]})' for i in range(dim)], dim),
                lambda xv, yv, cv, dv: py_pad4([max(xv[i], yv[i]) for i in range(dim)], dim), 0.0)

    if op == 'clamp':
        lo_v, hi_v = (-1, 1) if base == 'int' else (-0.25, 0.5)
        lo_s = f'{lo_v}h' if base == 'half' else str(lo_v)
        hi_s = f'{hi_v}h' if base == 'half' else str(hi_v)
        lo_e = lo_s if dim == 1 else f'{cg_type(base, dim)}({", ".join([lo_s]*dim)})'
        hi_e = hi_s if dim == 1 else f'{cg_type(base, dim)}({", ".join([hi_s]*dim)})'
        b_sl = [f'(({sx[i]} < {float(lo_v)}) ? {float(lo_v)} : (({sx[i]} > {float(hi_v)}) ? {float(hi_v)} : {sx[i]}))' for i in range(dim)]
        return (f'clamp({x_expr}, {lo_e}, {hi_e})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([max(float(lo_v), min(float(hi_v), xv[i])) for i in range(dim)], dim), 0.0)

    if op == 'lerp':
        if base == 'int':
            return None
        t_s = f'half({c_expr}.y)' if base == 'half' else (f'fixed({c_expr}.y)' if base == 'fixed' else f'{c_expr}.y')
        b_sl = [f'({sx[i]} + ({sy[i]} - {sx[i]}) * {sc[1]})' for i in range(dim)]
        return (f'lerp({x_expr}, {y_expr}, {t_s})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] + (yv[i] - xv[i]) * cv[1] for i in range(dim)], dim), 0.0)

    if op == 'step':
        if base == 'int':
            return None
        b_sl = [f'(({sy[i]} >= {sx[i]}) ? 1.0 : 0.0)' for i in range(dim)]
        return (f'step({x_expr}, {y_expr})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([1.0 if yv[i] >= xv[i] else 0.0 for i in range(dim)], dim), 0.0)

    if op == 'floor':
        if base == 'int':
            return None
        b_sl = [f'floor({sx[i]})' for i in range(dim)]
        return (f'floor({x_expr})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([float(math.floor(xv[i])) for i in range(dim)], dim), 0.0)

    if op == 'frac':
        if base == 'int':
            return None
        b_sl = [f'({sx[i]} - floor({sx[i]}))' for i in range(dim)]
        return (f'frac({x_expr})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([xv[i] - math.floor(xv[i]) for i in range(dim)], dim), 0.0)

    if op == 'sign':
        b_sl = [f'(({sx[i]} > 0.0) ? 1.0 : (({sx[i]} < 0.0) ? -1.0 : 0.0))' for i in range(dim)]
        return (f'sign({x_expr})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([1.0 if xv[i] > 0 else (-1.0 if xv[i] < 0 else 0.0) for i in range(dim)], dim), 0.0)

    if op == 'abs':
        b_sl = [f'(({sx[i]} < 0.0) ? -({sx[i]}) : {sx[i]})' for i in range(dim)]
        return (f'abs({x_expr})', dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([abs(xv[i]) for i in range(dim)], dim), 0.0)

    if op == 'neg_abs':
        # Test -abs(x) + abs(-y) - abs(-x) -> simplifies to abs(y) - 2*abs(x)! Wait: keep clean: -abs(x) + abs(-y)*0.5
        half_lit = '1' if base == 'int' else ('0.5h' if base == 'half' else '0.5')
        hmul = 1.0 if base == 'int' else 0.5
        a_ex = f'(-abs({x_expr}) + abs(-{y_expr}) * {half_lit})'
        b_sl = [f'(-(({sx[i]} < 0.0) ? -({sx[i]}) : {sx[i]}) + (({sy[i]} < 0.0) ? -({sy[i]}) : {sy[i]}) * {hmul})' for i in range(dim)]
        return (a_ex, dim, base, pad_s4(b_sl, dim),
                lambda xv, yv, cv, dv: py_pad4([-abs(xv[i]) + abs(yv[i]) * hmul for i in range(dim)], dim), 0.0)

    if op == 'dot':
        if dim < 2 or base == 'int':
            return None
        b_0 = ' + '.join(f'({sx[i]} * {sy[i]})' for i in range(dim))
        return (f'dot({x_expr}, {y_expr})', 1, base, pad_s4([b_0], 1),
                lambda xv, yv, cv, dv: py_pad4([sum(xv[i] * yv[i] for i in range(dim))], 1), 0.0)

    if op == 'cross':
        if dim != 3 or base == 'int':
            return None
        b_sl = [
            f'({sx[1]} * {sy[2]} - {sx[2]} * {sy[1]})',
            f'({sx[2]} * {sy[0]} - {sx[0]} * {sy[2]})',
            f'({sx[0]} * {sy[1]} - {sx[1]} * {sy[0]})',
        ]
        def pf(xv, yv, cv, dv):
            return py_pad4([xv[1]*yv[2]-xv[2]*yv[1], xv[2]*yv[0]-xv[0]*yv[2], xv[0]*yv[1]-xv[1]*yv[0]], 3)
        return (f'cross({x_expr}, {y_expr})', 3, base, pad_s4(b_sl, 3), pf, 0.0)

    if op == 'normalize':
        if dim < 2 or base in ('int', 'fixed'):
            return None
        # Use y_expr (guaranteed non-zero in all lanes!)
        d2 = ' + '.join(f'({sy[i]} * {sy[i]})' for i in range(dim))
        inv = f'rsqrt({d2})'
        b_sl = [f'({sy[i]} * {inv})' for i in range(dim)]
        def pf(xv, yv, cv, dv):
            mag = math.sqrt(sum(yv[i]*yv[i] for i in range(dim)))
            return py_pad4([yv[i] / mag for i in range(dim)], dim)
        return (f'normalize({y_expr})', dim, base, pad_s4(b_sl, dim), pf, 4e-4)

    if op == 'constructors':
        if dim == 1:
            a_ex = f'{cg_type(base, 4)}({x_expr})'
            b4 = [sx[0], sx[0], sx[0], sx[0]]
            return (a_ex, 4, base, b4, lambda xv, yv, cv, dv: [xv[0]] * 4, 0.0)
        elif dim == 2:
            a_ex = f'{cg_type(base, 4)}({x_expr}, {y_expr})'
            b4 = [sx[0], sx[1], sy[0], sy[1]]
            return (a_ex, 4, base, b4, lambda xv, yv, cv, dv: [xv[0], xv[1], yv[0], yv[1]], 0.0)
        elif dim == 3:
            a_ex = f'{cg_type(base, 4)}({x_expr}.xy, {y_expr}.z, {x_expr}.z)'
            b4 = [sx[0], sx[1], sy[2], sx[2]]
            return (a_ex, 4, base, b4, lambda xv, yv, cv, dv: [xv[0], xv[1], yv[2], xv[2]], 0.0)
        else:
            a_ex = f'{cg_type(base, 4)}({x_expr}.x, {y_expr}.yz, {x_expr}.w)'
            b4 = [sx[0], sy[1], sy[2], sx[3]]
            return (a_ex, 4, base, b4, lambda xv, yv, cv, dv: [xv[0], yv[1], yv[2], xv[3]], 0.0)

    if op == 'casts':
        # Test C-style casts between types!
        if base == 'float':
            a_ex = f'({cg_type("float", dim)})({cg_type("half", dim)}){x_expr}'
            return (a_ex, dim, 'float', pad_s4(sx[:dim], dim),
                    lambda xv, yv, cv, dv: py_pad4(xv[:dim], dim), 2e-3)
        elif base == 'half':
            a_ex = f'({cg_type("float", dim)}){x_expr}'
            return (a_ex, dim, 'float', pad_s4(sx[:dim], dim),
                    lambda xv, yv, cv, dv: py_pad4(xv[:dim], dim), 2e-3)
        elif base == 'fixed':
            a_ex = f'({cg_type("float", dim)}){x_expr}'
            return (a_ex, dim, 'float', pad_s4(sx[:dim], dim),
                    lambda xv, yv, cv, dv: py_pad4(xv[:dim], dim), 2e-3)
        elif base == 'int':
            # Explicit C-style cast from fractional float `a`!
            a_ex = f'({cg_type("int", dim)})(a{swz(dim)})'
            b_sl = [f'((a.{lanes[i]}) >= 0.0 ? floor(a.{lanes[i]}) : -floor(-(a.{lanes[i]})))' for i in range(dim)]
            return (a_ex, dim, 'int', pad_s4(b_sl, dim),
                    lambda xv, yv, cv, dv: py_pad4([float(int(xv[i])) for i in range(dim)], dim), 0.0)
        elif base == 'bool':
            a_ex = f'({cg_type("float", dim)})({cg_type("bool", dim)})(a{swz(dim)})'
            b_sl = [f'((a.{lanes[i]} != 0.0) ? 1.0 : 0.0)' for i in range(dim)]
            return (a_ex, dim, 'float', pad_s4(b_sl, dim),
                    lambda xv, yv, cv, dv: py_pad4([1.0 if xv[i] != 0.0 else 0.0 for i in range(dim)], dim), 0.0)

    if op == 'swizzle_rep':
        if dim == 1:
            a_ex = f'{x_expr}.xxxx'
            return (a_ex, 4, base, [sx[0]]*4, lambda xv, yv, cv, dv: [xv[0]]*4, 0.0)
        elif dim == 2:
            a_ex = f'{x_expr}.xxyx'
            return (a_ex, 4, base, [sx[0], sx[0], sx[1], sx[0]], lambda xv, yv, cv, dv: [xv[0], xv[0], xv[1], xv[0]], 0.0)
        elif dim == 3:
            a_ex = f'{x_expr}.zzyx'
            return (a_ex, 4, base, [sx[2], sx[2], sx[1], sx[0]], lambda xv, yv, cv, dv: [xv[2], xv[2], xv[1], xv[0]], 0.0)
        else:
            # Repeated lanes + chained read swizzle!
            a_ex = f'{x_expr}.wzyx.xxwz'
            # wzyx = [w, z, y, x]; .xxwz -> [w, w, x, y]
            return (a_ex, 4, base, [sx[3], sx[3], sx[0], sx[1]], lambda xv, yv, cv, dv: [xv[3], xv[3], xv[0], xv[1]], 0.0)

    return None


def apply_use(stage, use, expr_f4, scalar_exprs4, py_base_fn, d_expr='d'):
    """Wrap the float4 expression `expr_f4` in one of the 5 USE contexts.

    Returns (a_tail, a_top_helper, b_tail, py_final_fn).
    """
    def ret_stmt(e):
        return f'op = p; col = {e};' if stage == 'vp' else f'return {e};'

    lut_def = (
        'static const float4 _lut[4] = { '
        'float4(0.25, -0.5, 0.75, 1.0), '
        'float4(-0.5, 0.75, -0.25, 0.5), '
        'float4(0.75, 0.25, 0.5, -0.75), '
        'float4(-0.25, -0.75, 1.0, 0.25) }; '
    )
    b_sc = scalar_f4_builder('_r', scalar_exprs4)

    if use == 'return':
        a_tail = ret_stmt(expr_f4)
        b_tail = f'{b_sc} {ret_stmt("float4(_rx, _ry, _rz, _rw)")}'
        return a_tail, '', b_tail, py_base_fn

    if use == 'in_cond':
        a_tail = f'float4 _e = {expr_f4}; float4 _o; if (_e.x > 0.0) {{ _o = _e + {d_expr}; }} else {{ _o = _e - {d_expr}; }} {ret_stmt("_o")}'
        b_tail = (
            f'{b_sc} '
            f'float _ox = (_rx > 0.0) ? (_rx + d.x) : (_rx - d.x); '
            f'float _oy = (_rx > 0.0) ? (_ry + d.y) : (_ry - d.y); '
            f'float _oz = (_rx > 0.0) ? (_rz + d.z) : (_rz - d.z); '
            f'float _ow = (_rx > 0.0) ? (_rw + d.w) : (_rw - d.w); '
            f'{ret_stmt("float4(_ox, _oy, _oz, _ow)")}'
        )
        def pf(a, b, c, d):
            v = py_base_fn(a, b, c, d)
            return [v[i] + d[i] for i in range(4)] if v[0] > 0.0 else [v[i] - d[i] for i in range(4)]
        return a_tail, '', b_tail, pf

    if use == 'as_arg':
        hlp = 'float4 _useArg(float4 v, float4 k) { return v * k + v; } '
        a_tail = ret_stmt(f'_useArg({expr_f4}, {d_expr})')
        b_tail = (
            f'{b_sc} '
            f'float _ox = _rx * d.x + _rx; float _oy = _ry * d.y + _ry; '
            f'float _oz = _rz * d.z + _rz; float _ow = _rw * d.w + _rw; '
            f'{ret_stmt("float4(_ox, _oy, _oz, _ow)")}'
        )
        def pf(a, b, c, d):
            v = py_base_fn(a, b, c, d)
            return [v[i] * d[i] + v[i] for i in range(4)]
        return a_tail, hlp, b_tail, pf

    if use == 'twice_in_expr':
        # Evaluates the expression TWICE in one expression (no temp!)
        a_tail = ret_stmt(f'(({expr_f4}) * 0.5 + ({expr_f4}) * {d_expr})')
        b_tail = (
            f'{b_sc} '
            f'float _ox = _rx * 0.5 + _rx * d.x; float _oy = _ry * 0.5 + _ry * d.y; '
            f'float _oz = _rz * 0.5 + _rz * d.z; float _ow = _rw * 0.5 + _rw * d.w; '
            f'{ret_stmt("float4(_ox, _oy, _oz, _ow)")}'
        )
        def pf(a, b, c, d):
            v = py_base_fn(a, b, c, d)
            return [v[i] * 0.5 + v[i] * d[i] for i in range(4)]
        return a_tail, '', b_tail, pf

    if use == 'as_index':
        # Map expr.x into integer index {0, 1, 2, 3} cleanly (avoiding (int) cast which VP refuses!)
        # idx = floor(clamp(abs(expr.x), 0.0, 3.0)) -> exact integer 0, 1, 2, or 3!
        a_tail = (
            f'float4 _e = {expr_f4}; '
            f'int _idx = floor(clamp(abs(_e.x), 0.0, 3.0)); '
            f'{ret_stmt("_lut[_idx]")}'
        )
        # Scalarized selection in Form B (zero arrays!)
        b_tail = (
            f'{b_sc} '
            f'float _ax = (_rx < 0.0) ? -_rx : _rx; '
            f'float _cx = (_ax > 3.0) ? 3.0 : _ax; '
            f'float _ix = floor(_cx); '
            f'float _ox = (_ix < 0.5) ? 0.25 : ((_ix < 1.5) ? -0.5 : ((_ix < 2.5) ? 0.75 : -0.25)); '
            f'float _oy = (_ix < 0.5) ? -0.5 : ((_ix < 1.5) ? 0.75 : ((_ix < 2.5) ? 0.25 : -0.75)); '
            f'float _oz = (_ix < 0.5) ? 0.75 : ((_ix < 1.5) ? -0.25 : ((_ix < 2.5) ? 0.5 : 1.0)); '
            f'float _ow = (_ix < 0.5) ? 1.0 : ((_ix < 1.5) ? 0.5 : ((_ix < 2.5) ? -0.75 : 0.25)); '
            f'{ret_stmt("float4(_ox, _oy, _oz, _ow)")}'
        )
        def pf(a, b, c, d):
            v = py_base_fn(a, b, c, d)
            idx = int(math.floor(min(3.0, max(0.0, abs(v[0])))))
            return list(LUT4[idx])
        return a_tail, lut_def, b_tail, pf

    raise ValueError(use)


def make_source_setup(stage, source, base, dim):
    """Build Form A's source declarations, main parameter list, body preamble, and (x_expr, y_expr, c_expr, d_expr)
    plus uniform map builder and Python (x, y) extractor!
    """
    T = cg_type(base, dim)
    vp_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
    vp_out = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''
    fp_ret = ' : COLOR' if stage == 'fp' else ''
    rt = 'void' if stage == 'vp' else 'float4'

    # Standard scalar lanes for Form B (always reads a, b, c, d directly!)
    sx_std = ['a.x', 'a.y', 'a.z', 'a.w']
    sy_std = ['b.x', 'b.y', 'b.z', 'b.w']
    sc_std = ['c.x', 'c.y', 'c.z', 'c.w']

    if source == 'input':
        if base in ('float', 'half', 'fixed'):
            sig = f'{vp_in}{T} a_in : TEXCOORD0, {T} b_in : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
            # For casts on int/bool we also want `a` name; bind a_in
            if base == 'float' and dim == 4:
                sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
                return ('', sig, '', 'a', 'b', 'c', 'd', sx_std, sy_std, sc_std, lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))
            sig = f'{vp_in}{T} a : TEXCOORD0, {T} b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
            return ('', sig, '', 'a', 'b', 'c', 'd', sx_std, sy_std, sc_std, lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))
        else:
            # int / bool derived from TEXCOORD0/1
            sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
            pre = f'{T} xv = {narrow_expr("a", base, dim)}; {T} yv = {narrow_expr("b", base, dim)};'
            return ('', sig, pre, 'xv', 'yv', 'c', 'd', sx_std, sy_std, sc_std, lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))

    if source == 'uniform':
        if base in ('int', 'bool'):
            return None  # uniform int/bool patched as float32 constant registers varies; cover via float/half/fixed
        top = f'uniform {T} u0; uniform {T} u1; '
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        # Pass a -> u0, b -> u1 via uniform map!
        ufn = lambda a, b, c, d: {'u0': list(a[:dim]) + [0.0]*(4-dim), 'u1': list(b[:dim]) + [0.0]*(4-dim)}
        return (top, sig, '', 'u0', 'u1', 'c', 'd', sx_std, sy_std, sc_std, ufn, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))

    if source == 'uniform_array_const':
        if base != 'float' or dim != 4:
            return None
        top = 'uniform float4 ua[4]; '
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        ufn = lambda a, b, c, d: {'ua[0]': list(d), 'ua[1]': list(a), 'ua[2]': list(b), 'ua[3]': list(c)}
        return (top, sig, '', 'ua[1]', 'ua[2]', 'c', 'd', sx_std, sy_std, sc_std, ufn, lambda a, b, c, d: (list(a), list(b)))

    if source == 'uniform_array_runtime':
        if base != 'float' or dim != 4:
            return None
        top = 'uniform float4 ua[4]; '
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        # c.z is in {0, 1, 2, 3}; ua = [a, b, c, d] -> pick ua[idx] as x, b as y!
        pre = 'int _ui = floor(c.z);'
        ufn = lambda a, b, c, d: {'ua[0]': list(a), 'ua[1]': list(b), 'ua[2]': list(c), 'ua[3]': list(d)}
        sx_dyn = [
            f'((c.z < 0.5) ? a.{l} : ((c.z < 1.5) ? b.{l} : ((c.z < 2.5) ? c.{l} : d.{l})))'
            for l in 'xyzw'
        ]
        def xy_fn(a, b, c, d):
            arr = [a, b, c, d]
            return (list(arr[int(math.floor(c[2]))]), list(b))
        return (top, sig, pre, 'ua[_ui]', 'b', 'c', 'd', sx_dyn, sy_std, sc_std, ufn, xy_fn)

    if source == 'struct_member':
        if base in ('float', 'half', 'fixed'):
            # Struct entry input!
            if stage == 'vp':
                top = f'struct I {{ float4 p : POSITION; {T} a : TEXCOORD0; {T} b : TEXCOORD1; float4 c : TEXCOORD2; float4 d : TEXCOORD3; }}; '
            else:
                top = f'struct I {{ {T} a : TEXCOORD0; {T} b : TEXCOORD1; float4 c : TEXCOORD2; float4 d : TEXCOORD3; }}; '
            sig = f'I i{vp_out}'
            pre = 'float4 p = i.p; ' if stage == 'vp' else ''
            pre += 'float4 a = float4(0,0,0,0); ' if False else ''
            return (top, sig, pre, 'i.a', 'i.b', 'i.c', 'i.d', sx_std, sy_std, sc_std,
                    lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))
        else:
            top = f'struct S {{ {T} x; {T} y; }}; '
            sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
            pre = f'S s; s.x = {narrow_expr("a", base, dim)}; s.y = {narrow_expr("b", base, dim)};'
            return (top, sig, pre, 's.x', 's.y', 'c', 'd', sx_std, sy_std, sc_std,
                    lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))

    if source == 'nested_member':
        if base in ('float', 'half', 'fixed'):
            if stage == 'vp':
                top = f'struct K {{ {T} a : TEXCOORD0; {T} b : TEXCOORD1; }}; struct I {{ float4 p : POSITION; K k; float4 c : TEXCOORD2; float4 d : TEXCOORD3; }}; '
            else:
                top = f'struct K {{ {T} a : TEXCOORD0; {T} b : TEXCOORD1; }}; struct I {{ K k; float4 c : TEXCOORD2; float4 d : TEXCOORD3; }}; '
            sig = f'I i{vp_out}'
            pre = 'float4 p = i.p;' if stage == 'vp' else ''
            return (top, sig, pre, 'i.k.a', 'i.k.b', 'i.c', 'i.d', sx_std, sy_std, sc_std,
                    lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))
        else:
            top = f'struct K {{ {T} x; {T} y; }}; struct S {{ K k; }}; '
            sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
            pre = f'S s; s.k.x = {narrow_expr("a", base, dim)}; s.k.y = {narrow_expr("b", base, dim)};'
            return (top, sig, pre, 's.k.x', 's.k.y', 'c', 'd', sx_std, sy_std, sc_std,
                    lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))

    if source == 'matrix_row':
        if base != 'float' or dim != 4:
            return None
        top = 'uniform float4x4 um; '
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        ufn = lambda a, b, c, d: {'um[0]': list(d), 'um[1]': list(a), 'um[2]': list(b), 'um[3]': list(c)}
        return (top, sig, '', 'um[1]', 'um[2]', 'c', 'd', sx_std, sy_std, sc_std, ufn, lambda a, b, c, d: (list(a), list(b)))

    if source == 'matrix_col':
        if base != 'float' or dim != 4:
            return None
        # Local matrix built from (a, b, c, d); read column 0 via ._m00_m10_m20_m30 and column 1 via transpose(m)[1]
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        pre = 'float4x4 lm = float4x4(a, b, c, d);'
        # col 0 = (a.x, b.x, c.x, d.x), col 1 = (a.y, b.y, c.y, d.y) — wait: b could have 0? No, b is non-zero; what about c.y/d.y?
        # Safer: lm = float4x4(float4(a.x, b.x, c.x, d.x), float4(a.y, b.y, c.y, d.y), float4(a.z, b.z, c.z, d.z), float4(a.w, b.w, c.w, d.w))
        # so col 0 IS a and col 1 IS b!!
        pre = 'float4x4 lm = float4x4(float4(a.x, b.x, c.x, d.x), float4(a.y, b.y, c.y, d.y), float4(a.z, b.z, c.z, d.z), float4(a.w, b.w, c.w, d.w));'
        return ('', sig, pre, 'lm._m00_m10_m20_m30', 'lm._m01_m11_m21_m31', 'c', 'd', sx_std, sy_std, sc_std,
                lambda a, b, c, d: {}, lambda a, b, c, d: (list(a), list(b)))

    if source == 'matrix_elem':
        if base != 'float' or dim != 1:
            return None
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        pre = 'float4x4 lm = float4x4(d, a, b, c);'
        # lm[1][0] == a.x, lm[2][0] == b.x
        return ('', sig, pre, 'lm[1][0]', 'lm[2][0]', 'c', 'd', sx_std, sy_std, sc_std,
                lambda a, b, c, d: {}, lambda a, b, c, d: ([a[0]], [b[0]]))

    if source == 'static_const_array':
        if base != 'float' or dim != 4:
            return None
        top = (
            'static const float4 sca[4] = { '
            'float4(0.25, -0.5, 0.75, 1.0), '
            'float4(-0.5, 0.75, -0.25, 0.5), '
            'float4(0.75, 0.25, 0.5, -0.75), '
            'float4(-0.25, -0.75, 1.0, 0.25) }; '
        )
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        # Test runtime index `sca[floor(c.z)]` vs constant index `sca[1]`
        pre = 'int _si = floor(c.z);'
        sx_sca = [
            f'((c.z < 0.5) ? {LUT4[0][j]} : ((c.z < 1.5) ? {LUT4[1][j]} : ((c.z < 2.5) ? {LUT4[2][j]} : {LUT4[3][j]})))'
            for j in range(4)
        ]
        sy_sca = [str(LUT4[1][j]) for j in range(4)]
        def xy_fn(a, b, c, d):
            return (list(LUT4[int(math.floor(c[2]))]), list(LUT4[1]))
        return (top, sig, pre, 'sca[_si]', 'sca[1]', 'c', 'd', sx_sca, sy_sca, sc_std,
                lambda a, b, c, d: {}, xy_fn)

    if source == 'func_result':
        if base == 'int' or base == 'bool':
            top = f'{T} getX(float4 v) {{ return {narrow_expr("v", base, dim)}; }} {T} getY(float4 v) {{ return {narrow_expr("v", base, dim)}; }} '
        else:
            top = f'{T} getX(float4 v) {{ return {narrow_expr("v", base, dim)}; }} {T} getY(float4 v) {{ return {narrow_expr("v", base, dim)}; }} '
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        return (top, sig, '', 'getX(a)', 'getY(b)', 'c', 'd', sx_std, sy_std, sc_std,
                lambda a, b, c, d: {}, lambda a, b, c, d: (py_f_to_type(a, base, dim), py_f_to_type(b, base, dim)))

    return None


def gen_expr_case(stage, source, op, use, base, dim):
    if op == 'casts' and source != 'input':
        return None  # casts directly convert `a`
    setup = make_source_setup(stage, source, base, dim)
    if setup is None:
        return None
    top_s, sig_s, pre_s, x_ex, y_ex, c_ex, d_ex, sx_l, sy_l, sc_l, ufn, xy_fn = setup

    op_res = build_op_formA_and_scalarB(op, x_ex, y_ex, c_ex, d_ex, base, dim, sx_l, sy_l, sc_l)
    if op_res is None:
        return None
    a_op_ex, out_dim, out_base, b_s4, py_op_fn, extra_tol = op_res

    expr_f4 = pad_to_f4(a_op_ex, out_base, out_dim)
    base_py = (lambda a, b, c, d: py_op_fn(a, b, c, d)) if op == 'casts' else (lambda a, b, c, d: py_op_fn(*xy_fn(a, b, c, d), c, d))
    a_tail, use_top, b_tail, py_final_fn = apply_use(stage, use, expr_f4, b_s4, base_py, d_expr=d_ex)

    rt = 'void' if stage == 'vp' else 'float4'
    fp_ret = ' : COLOR' if stage == 'fp' else ''
    vp_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
    vp_out = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''

    a_src = f'{use_top}{top_s}{rt} main({sig_s}){fp_ret} {{ {pre_s} {a_tail} }}'
    b_src = f'{rt} main({vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}){fp_ret} {{ {b_tail} }}'

    vec_kind = 'fixed' if base == 'fixed' else ('int' if (base == 'int' and op != 'casts') else 'std')
    return {
        'id': f'{stage}__{source}__{op}__{use}__{base}{dim}',
        'stage': stage, 'source': source, 'op': op, 'use': use, 'type': f'{base}{dim}',
        'base': base, 'dim': dim, 'a_src': a_src, 'b_src': b_src,
        'vec_kind': vec_kind, 'ufn': ufn, 'py_fn': py_final_fn,
        'tol': max(TYPE_TOL[base], extra_tol),
    }


def gen_matrix_and_special_cases():
    """Matrix operations (mul_mv, mul_vm, mul_mm, transpose, matrix_elem _m12, input-struct matrix)
    across sources (local, uniform, struct_member, func_result) and all 5 uses + 2x2/3x3/4x4!
    """
    cases = []

    def mm_py(M, N):
        return [[sum(M[i][k] * N[k][j] for k in range(4)) for j in range(4)] for i in range(4)]

    def mv_py(M, v, n=4):
        return [sum(M[i][k] * v[k] for k in range(n)) for i in range(n)]

    def vm_py(v, M, n=4):
        return [sum(v[k] * M[k][j] for k in range(n)) for j in range(n)]

    def tr_py(M):
        return [[M[j][i] for j in range(4)] for i in range(4)]

    # Build literal float4x4 Cg string from MAT_M / MAT_N
    def mat_lit(M, n=4):
        rows = ', '.join(
            f'float{n}(' + ', '.join(str(M[i][j]) for j in range(n)) + ')'
            for i in range(n)
        )
        return f'float{n}x{n}({rows})'

    for stage in ('vp', 'fp'):
        rt = 'void' if stage == 'vp' else 'float4'
        fp_ret = ' : COLOR' if stage == 'fp' else ''
        vp_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
        vp_out = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'

        # Test mul_mv, mul_vm, mul_mm, transpose on BOTH local float4x4 AND uniform float4x4 across all 5 uses!
        for msrc in ('local_mat', 'uniform_mat'):
            for use in ('return', 'in_cond', 'as_index', 'as_arg', 'twice_in_expr'):
                if msrc == 'uniform_mat':
                    top = 'uniform float4x4 um; uniform float4x4 un; '
                    pre = ''
                    mname, nname = 'um', 'un'
                    ufn = lambda a, b, c, d: {
                        'um[0]': MAT_M[0], 'um[1]': MAT_M[1], 'um[2]': MAT_M[2], 'um[3]': MAT_M[3],
                        'un[0]': MAT_N[0], 'un[1]': MAT_N[1], 'un[2]': MAT_N[2], 'un[3]': MAT_N[3],
                    }
                else:
                    top = ''
                    pre = f'float4x4 lm = {mat_lit(MAT_M)}; float4x4 ln = {mat_lit(MAT_N)};'
                    mname, nname = 'lm', 'ln'
                    ufn = lambda a, b, c, d: {}

                # 1) mul(M, a)
                s_mv = [
                    ' + '.join(f'({MAT_M[i][k]} * a.{"xyzw"[k]})' for k in range(4))
                    for i in range(4)
                ]
                a_t, u_top, b_t, pfn = apply_use(stage, use, f'mul({mname}, a)', s_mv, lambda a, b, c, d: mv_py(MAT_M, a))
                cases.append({
                    'id': f'{stage}__{msrc}__mul_mv__{use}__float4',
                    'stage': stage, 'source': msrc, 'op': 'mul_mv', 'use': use, 'type': 'float4',
                    'base': 'float', 'dim': 4,
                    'a_src': f'{u_top}{top}{rt} main({sig}){fp_ret} {{ {pre} {a_t} }}',
                    'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                    'vec_kind': 'std', 'ufn': ufn, 'py_fn': pfn, 'tol': 1e-4,
                })

                # 2) mul(a, M)
                s_vm = [
                    ' + '.join(f'(a.{"xyzw"[k]} * {MAT_M[k][j]})' for k in range(4))
                    for j in range(4)
                ]
                a_t, u_top, b_t, pfn = apply_use(stage, use, f'mul(a, {mname})', s_vm, lambda a, b, c, d: vm_py(a, MAT_M))
                cases.append({
                    'id': f'{stage}__{msrc}__mul_vm__{use}__float4',
                    'stage': stage, 'source': msrc, 'op': 'mul_vm', 'use': use, 'type': 'float4',
                    'base': 'float', 'dim': 4,
                    'a_src': f'{u_top}{top}{rt} main({sig}){fp_ret} {{ {pre} {a_t} }}',
                    'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                    'vec_kind': 'std', 'ufn': ufn, 'py_fn': pfn, 'tol': 1e-4,
                })

                # 3) mul(M, N) * a -> mul(mul(M, N), a)
                MN = mm_py(MAT_M, MAT_N)
                s_mm = [
                    ' + '.join(f'({MN[i][k]} * a.{"xyzw"[k]})' for k in range(4))
                    for i in range(4)
                ]
                a_t, u_top, b_t, pfn = apply_use(stage, use, f'mul(mul({mname}, {nname}), a)', s_mm, lambda a, b, c, d, MN=MN: mv_py(MN, a))
                cases.append({
                    'id': f'{stage}__{msrc}__mul_mm__{use}__float4',
                    'stage': stage, 'source': msrc, 'op': 'mul_mm', 'use': use, 'type': 'float4',
                    'base': 'float', 'dim': 4,
                    'a_src': f'{u_top}{top}{rt} main({sig}){fp_ret} {{ {pre} {a_t} }}',
                    'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                    'vec_kind': 'std', 'ufn': ufn, 'py_fn': pfn, 'tol': 1e-4,
                })

                # 4) transpose(M) * a -> mul(transpose(M), a)
                MT = tr_py(MAT_M)
                s_tr = [
                    ' + '.join(f'({MT[i][k]} * a.{"xyzw"[k]})' for k in range(4))
                    for i in range(4)
                ]
                a_t, u_top, b_t, pfn = apply_use(stage, use, f'mul(transpose({mname}), a)', s_tr, lambda a, b, c, d, MT=MT: mv_py(MT, a))
                cases.append({
                    'id': f'{stage}__{msrc}__transpose__{use}__float4',
                    'stage': stage, 'source': msrc, 'op': 'transpose', 'use': use, 'type': 'float4',
                    'base': 'float', 'dim': 4,
                    'a_src': f'{u_top}{top}{rt} main({sig}){fp_ret} {{ {pre} {a_t} }}',
                    'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                    'vec_kind': 'std', 'ufn': ufn, 'py_fn': pfn, 'tol': 1e-4,
                })

        # 3x3 and 2x2 mul_mv, mul_vm, transpose on local matrices + dynamic matrix built from inputs a,b,c,d!
        for n in (2, 3):
            pre_n = f'float{n}x{n} lm = {mat_lit(MAT_M, n)};'
            # mul(lm, a.xy[z])
            s_mv = [' + '.join(f'({MAT_M[i][k]} * a.{"xyzw"[k]})' for k in range(n)) for i in range(n)]
            s_mv4 = s_mv + (['0.5', '-0.25'] if n == 2 else ['0.5'])
            a_t, u_top, b_t, pfn = apply_use(stage, 'return', pad_to_f4(f'mul(lm, a{swz(n)})', 'float', n), s_mv4,
                                             lambda a, b, c, d, n=n: py_pad4(mv_py(MAT_M, a, n), n))
            cases.append({
                'id': f'{stage}__local_mat__mul_mv__return__float{n}',
                'stage': stage, 'source': 'local_mat', 'op': 'mul_mv', 'use': 'return', 'type': f'float{n}',
                'base': 'float', 'dim': n,
                'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_n} {a_t} }}',
                'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
            })

            s_vm = [' + '.join(f'(a.{"xyzw"[k]} * {MAT_M[k][j]})' for k in range(n)) for j in range(n)]
            s_vm4 = s_vm + (['0.5', '-0.25'] if n == 2 else ['0.5'])
            a_t, u_top, b_t, pfn = apply_use(stage, 'return', pad_to_f4(f'mul(a{swz(n)}, lm)', 'float', n), s_vm4,
                                             lambda a, b, c, d, n=n: py_pad4(vm_py(a, MAT_M, n), n))
            cases.append({
                'id': f'{stage}__local_mat__mul_vm__return__float{n}',
                'stage': stage, 'source': 'local_mat', 'op': 'mul_vm', 'use': 'return', 'type': f'float{n}',
                'base': 'float', 'dim': n,
                'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_n} {a_t} }}',
                'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
            })

        # Dynamic matrix built from inputs `float4x4 dm = float4x4(a, b, c, d);`: test mul_mv, mul_vm, transpose, _m12!
        pre_dm = 'float4x4 dm = float4x4(a, b, c, d);'
        s_dmv = [
            f'(a.x*d.x + a.y*d.y + a.z*d.z + a.w*d.w)',
            f'(b.x*d.x + b.y*d.y + b.z*d.z + b.w*d.w)',
            f'(c.x*d.x + c.y*d.y + c.z*d.z + c.w*d.w)',
            f'(d.x*d.x + d.y*d.y + d.z*d.z + d.w*d.w)',
        ]
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'mul(dm, d)', s_dmv, lambda a, b, c, d: mv_py([a, b, c, d], d))
        cases.append({
            'id': f'{stage}__dyn_mat__mul_mv__return__float4',
            'stage': stage, 'source': 'dyn_mat', 'op': 'mul_mv', 'use': 'return', 'type': 'float4',
            'base': 'float', 'dim': 4,
            'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_dm} {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
        })

        s_dvm = [
            f'(d.x*a.x + d.y*b.x + d.z*c.x + d.w*d.x)',
            f'(d.x*a.y + d.y*b.y + d.z*c.y + d.w*d.y)',
            f'(d.x*a.z + d.y*b.z + d.z*c.z + d.w*d.z)',
            f'(d.x*a.w + d.y*b.w + d.z*c.w + d.w*d.w)',
        ]
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'mul(d, dm)', s_dvm, lambda a, b, c, d: vm_py(d, [a, b, c, d]))
        cases.append({
            'id': f'{stage}__dyn_mat__mul_vm__return__float4',
            'stage': stage, 'source': 'dyn_mat', 'op': 'mul_vm', 'use': 'return', 'type': 'float4',
            'base': 'float', 'dim': 4,
            'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_dm} {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
        })

        # Matrix _m12 / _12 element read
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'float4(dm._m01, dm._m12, dm._m23, dm._m30)',
                                         ['a.y', 'b.z', 'c.w', 'd.x'], lambda a, b, c, d: [a[1], b[2], c[3], d[0]])
        cases.append({
            'id': f'{stage}__matrix_elem__swz_mij__return__float4',
            'stage': stage, 'source': 'matrix_elem', 'op': 'swizzle_rep', 'use': 'return', 'type': 'float4',
            'base': 'float', 'dim': 4,
            'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_dm} {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
        })

        # Matrix 1-based _12 / _23 / _34 / _41 element read
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'float4(dm._12, dm._23, dm._34, dm._41)',
                                         ['a.y', 'b.z', 'c.w', 'd.x'], lambda a, b, c, d: [a[1], b[2], c[3], d[0]])
        cases.append({
            'id': f'{stage}__matrix_elem__swz_1based__return__float4',
            'stage': stage, 'source': 'matrix_elem', 'op': 'swizzle_rep', 'use': 'return', 'type': 'float4',
            'base': 'float', 'dim': 4,
            'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_dm} {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
        })

        # Non-square matrix mul: float3x4 * float4 and float3 * float3x4!
        m34 = [MAT_M[0], MAT_M[1], MAT_M[2]]
        pre_34 = 'float3x4 m34 = float3x4(a, b, c);'
        s_34v = [
            f'(a.x*d.x + a.y*d.y + a.z*d.z + a.w*d.w)',
            f'(b.x*d.x + b.y*d.y + b.z*d.z + b.w*d.w)',
            f'(c.x*d.x + c.y*d.y + c.z*d.z + c.w*d.w)',
            '0.5',
        ]
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'float4(mul(m34, d), 0.5)', s_34v,
                                         lambda a, b, c, d: [sum(r[k]*d[k] for k in range(4)) for r in (a, b, c)] + [0.5])
        cases.append({
            'id': f'{stage}__dyn_mat3x4__mul_mv__return__float3',
            'stage': stage, 'source': 'dyn_mat', 'op': 'mul_mv', 'use': 'return', 'type': 'float3',
            'base': 'float', 'dim': 3,
            'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_34} {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
        })

        s_v34 = [
            f'(d.x*a.x + d.y*b.x + d.z*c.x)',
            f'(d.x*a.y + d.y*b.y + d.z*c.y)',
            f'(d.x*a.z + d.y*b.z + d.z*c.z)',
            f'(d.x*a.w + d.y*b.w + d.z*c.w)',
        ]
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'mul(d.xyz, m34)', s_v34,
                                         lambda a, b, c, d: [d[0]*a[j] + d[1]*b[j] + d[2]*c[j] for j in range(4)])
        cases.append({
            'id': f'{stage}__dyn_mat3x4__mul_vm__return__float4',
            'stage': stage, 'source': 'dyn_mat', 'op': 'mul_vm', 'use': 'return', 'type': 'float4',
            'base': 'float', 'dim': 4,
            'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {pre_34} {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 1e-4,
        })

        # Dynamic index into uniform float4x4 `um[idx]`!
        top_u = 'uniform float4x4 um; '
        s_ur = [f'((c.z < 0.5) ? {MAT_M[0][j]} : ((c.z < 1.5) ? {MAT_M[1][j]} : ((c.z < 2.5) ? {MAT_M[2][j]} : {MAT_M[3][j]})))' for j in range(4)]
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'um[int(floor(c.z))]' if stage=='fp' else 'um[floor(c.z)]', s_ur,
                                         lambda a, b, c, d: list(MAT_M[int(math.floor(c[2]))]))
        cases.append({
            'id': f'{stage}__uniform_mat__dyn_row__return__float4',
            'stage': stage, 'source': 'matrix_row', 'op': 'swizzle_rep', 'use': 'return', 'type': 'float4',
            'base': 'float', 'dim': 4,
            'a_src': f'{u_top}{top_u}{rt} main({sig}){fp_ret} {{ {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std',
            'ufn': lambda a, b, c, d: {'um[0]': MAT_M[0], 'um[1]': MAT_M[1], 'um[2]': MAT_M[2], 'um[3]': MAT_M[3]},
            'py_fn': pfn, 'tol': 1e-4,
        })

        # Cast-as-source constructor cases (mixed half/float/fixed lanes, local var, and half4 entry)
        cast_specs = [
            ('cast_half3_f', '', 'float4((half3)a.xyz, b.x)', ['a.x', 'a.y', 'a.z', 'b.x'],
             lambda a, b, c, d: [a[0], a[1], a[2], b[0]]),
            ('cast_half3_h', '', 'float4((half3)a.xyz, (half)b.x)', ['a.x', 'a.y', 'a.z', 'b.x'],
             lambda a, b, c, d: [a[0], a[1], a[2], b[0]]),
            ('cast_half3_local_lit', 'half3 h = (half3)a.xyz;', 'float4(h, 1.0)', ['a.x', 'a.y', 'a.z', '1.0'],
             lambda a, b, c, d: [a[0], a[1], a[2], 1.0]),
            ('cast_half3_local_mul2', 'float4 v = float4((half3)a.xyz, b.x);', 'v * 2.0',
             ['(a.x * 2.0)', '(a.y * 2.0)', '(a.z * 2.0)', '(b.x * 2.0)'],
             lambda a, b, c, d: [a[0] * 2.0, a[1] * 2.0, a[2] * 2.0, b[0] * 2.0]),
            ('cast_half4_copy_w_ret', 'float4 v = (half4)a; v.w = b.x;', 'v',
             ['a.x', 'a.y', 'a.z', 'b.x'],
             lambda a, b, c, d: [a[0], a[1], a[2], b[0]]),
            ('cast_half4_copy_w_mul2', 'float4 v = (half4)a; v.w = b.x;', 'v * 2.0',
             ['(a.x * 2.0)', '(a.y * 2.0)', '(a.z * 2.0)', '(b.x * 2.0)'],
             lambda a, b, c, d: [a[0] * 2.0, a[1] * 2.0, a[2] * 2.0, b[0] * 2.0]),
            ('cast_half4_copy_x_mul2', 'float4 v = (half4)a; v.x = b.x;', 'v * 2.0',
             ['(b.x * 2.0)', '(a.y * 2.0)', '(a.z * 2.0)', '(a.w * 2.0)'],
             lambda a, b, c, d: [b[0] * 2.0, a[1] * 2.0, a[2] * 2.0, a[3] * 2.0]),
            ('cast_half4_copy_zw_mul2', 'float4 v = (half4)a; v.zw = b.zw;', 'v * 2.0',
             ['(a.x * 2.0)', '(a.y * 2.0)', '(b.z * 2.0)', '(b.w * 2.0)'],
             lambda a, b, c, d: [a[0] * 2.0, a[1] * 2.0, b[2] * 2.0, b[3] * 2.0]),
            ('cast_half3_scalar_unpack_ctrl', 'half3 h = (half3)a.xyz; float4 v = float4(h.x, h.y, h.z, b.x);', 'v * 2.0',
             ['(a.x * 2.0)', '(a.y * 2.0)', '(a.z * 2.0)', '(b.x * 2.0)'],
             lambda a, b, c, d: [a[0] * 2.0, a[1] * 2.0, a[2] * 2.0, b[0] * 2.0]),
            ('cast_half2_f2', '', 'float4((half2)a.xy, b.zw)', ['a.x', 'a.y', 'b.z', 'b.w'],
             lambda a, b, c, d: [a[0], a[1], b[2], b[3]]),
            ('cast_half1_f3', '', 'float4((half)a.x, b.yzw)', ['a.x', 'b.y', 'b.z', 'b.w'],
             lambda a, b, c, d: [a[0], b[1], b[2], b[3]]),
            ('cast_fixed3_f', '', 'float4((fixed3)a.xyz, b.x)', ['a.x', 'a.y', 'a.z', 'b.x'],
             lambda a, b, c, d: [a[0], a[1], a[2], b[0]]),
        ]
        for cname, cpre, cexpr, cb4, cpy in cast_specs:
            a_t, u_top, b_t, pfn = apply_use(stage, 'return', cexpr, cb4, cpy)
            cases.append({
                'id': f'{stage}__cast_src__{cname}__return__half3',
                'stage': stage, 'source': 'cast_src', 'op': cname, 'use': 'return', 'type': 'half3',
                'base': 'half', 'dim': 3,
                'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {cpre} {a_t} }}',
                'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
                'vec_kind': 'fixed' if 'fixed' in cname else 'std',
                'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 2e-3,
            })

        # Control: half3 input a, float4(a * a, 1.0) (expected clean)
        sig_h3 = f'{vp_in}half3 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        a_t, u_top, b_t, pfn = apply_use(stage, 'return', 'float4(a * a, 1.0)',
                                         ['(a.x * a.x)', '(a.y * a.y)', '(a.z * a.z)', '1.0'],
                                         lambda a, b, c, d: [a[0]*a[0], a[1]*a[1], a[2]*a[2], 1.0])
        cases.append({
            'id': f'{stage}__cast_src__half3_mul_lit__return__half3',
            'stage': stage, 'source': 'cast_src', 'op': 'half3_mul_lit', 'use': 'return', 'type': 'half3',
            'base': 'half', 'dim': 3,
            'a_src': f'{u_top}{rt} main({sig_h3}){fp_ret} {{ {a_t} }}',
            'b_src': f'{rt} main({sig}){fp_ret} {{ {b_t} }}',
            'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 2e-3,
        })

        # FP-only half4 entry returning float4((half3)a.xyz, b.x)
        if stage == 'fp':
            a_t, u_top, b_t, pfn = apply_use('fp', 'return', 'float4((half3)a.xyz, b.x)',
                                             ['a.x', 'a.y', 'a.z', 'b.x'],
                                             lambda a, b, c, d: [a[0], a[1], a[2], b[0]])
            cases.append({
                'id': 'fp__cast_src__half4_ret_half3_f__return__half4',
                'stage': 'fp', 'source': 'cast_src', 'op': 'half4_ret_half3_f', 'use': 'return', 'type': 'half4',
                'base': 'half', 'dim': 4,
                'a_src': f'{u_top}half4 main({sig}) : COLOR {{ {a_t} }}',
                'b_src': f'float4 main({sig}) : COLOR {{ {b_t} }}',
                'vec_kind': 'std', 'ufn': lambda a, b, c, d: {}, 'py_fn': pfn, 'tol': 2e-3,
            })

    return cases


def gen_converted_index_cases():
    """Array indexing from converted int values (int k = a.x and int k = (int)a.x),
    alone and with positive/negative offsets, in direct reads, ?:, if/else,
    nested ?:, lerp+step, and runtime loop bounds.

    Every test vector keeps the index of every taken read strictly inside [0, 7].
    Form B uses plain float floor-based truncation and scalar float4 selection
    (no integer conversions and no array indexing), cross-checked against Python.
    """
    cases = []
    u_vals = {f'u[{i}]': [100.0 + i, 10.0 + i, float(i), 1.0] for i in range(8)}
    v_vals = {f'v[{i}]': [200.0 + i, 20.0 + i, float(i), 1.0] for i in range(8)}
    unifs_uv = {**u_vals, **v_vals}
    unifs_u = dict(u_vals)
    unifs_v = dict(v_vals)

    def trunc_i(x):
        return int(math.floor(x)) if x >= 0.0 else -int(math.floor(-x))

    def u_at(idx):
        return [100.0 + idx, 10.0 + idx, float(idx), 1.0]

    def v_at(idx):
        return [200.0 + idx, 20.0 + idx, float(idx), 1.0]

    def cg_sel_table(var_name, base_c, sec_c):
        # Plain-float scalar table lookup for integer-valued float `var_name` in [0..7]
        e = f'float4({base_c + 7.0}, {sec_c + 7.0}, 7.0, 1.0)'
        for idx in range(6, -1, -1):
            e = f'(({var_name} < {idx + 0.5}) ? float4({base_c + idx:.1f}, {sec_c + idx:.1f}, {idx:.1f}, 1.0) : ({e}))'
        return e

    def vec_list(triples):
        # triples of (a.x, b.x, c.x) -> (a, b, c, d) 4-tuples
        return [([ax, 0.25, -0.5, 1.0], [bx, -0.25, 0.5, 1.0], [cx, 0.5, -0.25, 1.0], [1.0, 0.5, -0.5, 1.0])
                for ax, bx, cx in triples]

    u_sel = cg_sel_table('kf', 100.0, 10.0)
    vp5_sel = cg_sel_table('kfp5', 200.0, 20.0)
    vm2_sel = cg_sel_table('kfm2', 200.0, 20.0)
    kf_decl = 'float kf = (a.x >= 0.0) ? floor(a.x) : -floor(-a.x); float kfp5 = kf + 5.0; float kfm2 = kf - 2.0;'

    shapes = [
        # (op_name, unif_decl, unif_dict, a_body_tpl, b_body, vecs, py_fn)
        ('direct_plain', 'uniform float4 u[8]; ', unifs_u,
         '{kdecl} float4 res = u[k];',
         f'{kf_decl} float4 res = {u_sel};',
         vec_list([(0.0, 0, 0), (0.5, 0, 0), (1.0, 0, 0), (1.5, 0, 0), (2.5, 0, 0), (4.0, 0, 0), (6.5, 0, 0), (7.0, 0, 0)]),
         lambda a, b, c, d: u_at(trunc_i(a[0]))),

        ('direct_pos_off', 'uniform float4 v[8]; ', unifs_v,
         '{kdecl} float4 res = v[k + 5];',
         f'{kf_decl} float4 res = {vp5_sel};',
         vec_list([(-5.0, 0, 0), (-4.5, 0, 0), (-3.0, 0, 0), (-2.5, 0, 0), (-1.5, 0, 0), (-1.0, 0, 0), (-0.5, 0, 0), (0.0, 0, 0), (0.5, 0, 0), (1.5, 0, 0), (2.0, 0, 0)]),
         lambda a, b, c, d: v_at(trunc_i(a[0]) + 5)),

        ('direct_neg_off', 'uniform float4 v[8]; ', unifs_v,
         '{kdecl} float4 res = v[k - 2];',
         f'{kf_decl} float4 res = {vm2_sel};',
         vec_list([(2.0, 0, 0), (2.5, 0, 0), (3.0, 0, 0), (3.5, 0, 0), (5.5, 0, 0), (7.5, 0, 0), (9.0, 0, 0)]),
         lambda a, b, c, d: v_at(trunc_i(a[0]) - 2)),

        ('ternary', 'uniform float4 u[8]; uniform float4 v[8]; ', unifs_uv,
         '{kdecl} float4 res = (b.x > 0.0) ? v[k + 5] : u[k];',
         f'{kf_decl} float4 res = (b.x > 0.0) ? ({vp5_sel}) : ({u_sel});',
         vec_list([(-3.5, 1.0, 0), (-2.5, 1.0, 0), (-1.5, 1.0, 0), (-1.0, 1.0, 0), (-0.5, 1.0, 0), (0.0, 1.0, 0), (1.5, 1.0, 0),
                   (0.0, -1.0, 0), (0.5, -1.0, 0), (1.5, -1.0, 0), (3.0, -1.0, 0), (5.5, -1.0, 0)]),
         lambda a, b, c, d: v_at(trunc_i(a[0]) + 5) if b[0] > 0.0 else u_at(trunc_i(a[0]))),

        ('if_else', 'uniform float4 u[8]; uniform float4 v[8]; ', unifs_uv,
         '{kdecl} float4 res; if (b.x > 0.0) {{ res = v[k + 5]; }} else {{ res = u[k]; }}',
         f'{kf_decl} float4 res; if (b.x > 0.0) {{ res = {vp5_sel}; }} else {{ res = {u_sel}; }}',
         vec_list([(-3.5, 1.0, 0), (-2.5, 1.0, 0), (-1.5, 1.0, 0), (-1.0, 1.0, 0), (-0.5, 1.0, 0), (0.0, 1.0, 0), (1.5, 1.0, 0),
                   (0.0, -1.0, 0), (0.5, -1.0, 0), (1.5, -1.0, 0), (3.0, -1.0, 0), (5.5, -1.0, 0)]),
         lambda a, b, c, d: v_at(trunc_i(a[0]) + 5) if b[0] > 0.0 else u_at(trunc_i(a[0]))),

        ('nested_ternary', 'uniform float4 u[8]; uniform float4 v[8]; ', unifs_uv,
         '{kdecl} float4 res = (b.x > 0.0) ? ((c.x > 0.0) ? v[k + 5] : v[k - 2]) : u[k];',
         f'{kf_decl} float4 res = (b.x > 0.0) ? ((c.x > 0.0) ? ({vp5_sel}) : ({vm2_sel})) : ({u_sel});',
         vec_list([(-3.5, 1.0, 1.0), (-2.5, 1.0, 1.0), (-1.5, 1.0, 1.0), (-0.5, 1.0, 1.0), (1.5, 1.0, 1.0),
                   (2.0, 1.0, -1.0), (2.5, 1.0, -1.0), (4.5, 1.0, -1.0), (7.5, 1.0, -1.0),
                   (0.0, -1.0, 1.0), (1.5, -1.0, -1.0), (3.5, -1.0, 1.0)]),
         lambda a, b, c, d: (v_at(trunc_i(a[0]) + 5) if c[0] > 0.0 else v_at(trunc_i(a[0]) - 2)) if b[0] > 0.0 else u_at(trunc_i(a[0]))),

        ('lerp_step', 'uniform float4 u[8]; uniform float4 v[8]; ', unifs_uv,
         '{kdecl} float4 res = lerp(v[k + 5], u[k], step(0.5, b.x));',
         f'{kf_decl} float4 res = (b.x < 0.5) ? ({vp5_sel}) : ({u_sel});',
         vec_list([(-3.5, 0.0, 0), (-2.5, 0.0, 0), (-1.5, 0.0, 0), (-1.0, 0.0, 0), (-0.5, 0.0, 0), (0.0, 0.0, 0), (1.5, 0.0, 0),
                   (0.0, 1.0, 0), (0.5, 1.0, 0), (1.5, 1.0, 0), (3.5, 1.0, 0)]),
         lambda a, b, c, d: v_at(trunc_i(a[0]) + 5) if b[0] < 0.5 else u_at(trunc_i(a[0]))),

        ('loop_bound', 'uniform float4 u[8]; ', unifs_u,
         '{kdecl} float4 res = float4(0.0, 0.0, 0.0, 0.0); for (int i = 0; i < k; ++i) {{ res += u[i]; }}',
         f'{kf_decl} float4 res = float4(0.0, 0.0, 0.0, 0.0); '
         'if (kf > 0.5) res += float4(100.0, 10.0, 0.0, 1.0); '
         'if (kf > 1.5) res += float4(101.0, 11.0, 1.0, 1.0); '
         'if (kf > 2.5) res += float4(102.0, 12.0, 2.0, 1.0); '
         'if (kf > 3.5) res += float4(103.0, 13.0, 3.0, 1.0);',
         vec_list([(-2.5, 0, 0), (-1.0, 0, 0), (-0.5, 0, 0), (0.0, 0, 0), (0.5, 0, 0), (1.0, 0, 0), (1.5, 0, 0), (2.5, 0, 0), (3.5, 0, 0), (4.0, 0, 0)]),
         lambda a, b, c, d: [sum(u_at(i)[j] for i in range(max(0, trunc_i(a[0])))) for j in range(4)]),

        ('loop_bound_accum', '', {},
         '{kdecl} float4 res = float4(0.0, 0.0, 0.0, 0.0); for (int i = 0; i < k; ++i) {{ res += float4(1.0, 0.5, 0.25, 0.125); }}',
         f'{kf_decl} float cnt = max(0.0, kf); float4 res = float4(cnt * 1.0, cnt * 0.5, cnt * 0.25, cnt * 0.125);',
         vec_list([(-2.5, 0, 0), (-1.0, 0, 0), (-0.5, 0, 0), (0.0, 0, 0), (0.5, 0, 0), (1.0, 0, 0), (1.5, 0, 0), (2.5, 0, 0), (3.5, 0, 0), (4.0, 0, 0)]),
         lambda a, b, c, d: [max(0, trunc_i(a[0])) * w for w in (1.0, 0.5, 0.25, 0.125)]),
    ]

    for stage in ('vp', 'fp'):
        vp_in = 'float4 p : POSITION, ' if stage == 'vp' else ''
        vp_out = ', out float4 op : POSITION, out float4 col : COLOR0' if stage == 'vp' else ''
        rt = 'void' if stage == 'vp' else 'float4'
        fp_ret = '' if stage == 'vp' else ' : COLOR'
        sig = f'{vp_in}float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3{vp_out}'
        ret_stmt = 'op = p; col = res;' if stage == 'vp' else 'return res;'

        for src_kind, kdecl in (('conv_idx_decl', 'int k = a.x;'), ('conv_idx_cast', 'int k = (int)a.x;')):
            for op_name, u_top, u_dict, a_tpl, b_body, vecs, py_fn in shapes:
                a_body = a_tpl.format(kdecl=kdecl)
                cases.append({
                    'id': f'{stage}__{src_kind}__{op_name}__as_index__int1',
                    'stage': stage, 'source': src_kind, 'op': op_name, 'use': 'as_index', 'type': 'int1',
                    'base': 'int', 'dim': 1,
                    'a_src': f'{u_top}{rt} main({sig}){fp_ret} {{ {a_body} {ret_stmt} }}',
                    'b_src': f'{rt} main({sig}){fp_ret} {{ {b_body} {ret_stmt} }}',
                    'vec_kind': 'conv_idx', 'vecs': vecs,
                    'ufn': (lambda ud: (lambda a, b, c, d: ud))(u_dict),
                    'py_fn': py_fn, 'tol': 1e-3,
                })
    return cases


def build_proof_mutants():
    """5 intentional wrong-result mutants in Form A; generator proof must catch ALL 5 as WRONG."""
    mutants = [
        # 1. Swapped lane in VP add
        {
            'id': 'proof_1_swapped_lane_vp', 'stage': 'vp', 'source': 'input', 'op': 'add', 'use': 'return',
            'type': 'float4', 'base': 'float', 'dim': 4, 'vec_kind': 'std', 'tol': 1e-4,
            'ufn': lambda a, b, c, d: {},
            'py_fn': lambda a, b, c, d: [a[i] + b[i] for i in range(4)],
            'a_src': 'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col : COLOR0) { op = p; col = (a + b).yxzw; }',
            'b_src': 'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col : COLOR0) { float rx = a.x + b.x; float ry = a.y + b.y; float rz = a.z + b.z; float rw = a.w + b.w; op = p; col = float4(rx, ry, rz, rw); }',
        },
        # 2. Wrong sign on -abs(a) in FP
        {
            'id': 'proof_2_wrong_sign_fp', 'stage': 'fp', 'source': 'input', 'op': 'neg_abs', 'use': 'return',
            'type': 'float4', 'base': 'float', 'dim': 4, 'vec_kind': 'std', 'tol': 1e-4,
            'ufn': lambda a, b, c, d: {},
            'py_fn': lambda a, b, c, d: [-abs(x) for x in a],
            'a_src': 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR { return abs(a); }',
            'b_src': 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR { float rx = -((a.x < 0.0) ? -a.x : a.x); float ry = -((a.y < 0.0) ? -a.y : a.y); float rz = -((a.z < 0.0) ? -a.z : a.z); float rw = -((a.w < 0.0) ? -a.w : a.w); return float4(rx, ry, rz, rw); }',
        },
        # 3. Wrong mul order mul(a, m) instead of mul(m, a) in VP
        {
            'id': 'proof_3_wrong_mul_order_vp', 'stage': 'vp', 'source': 'local_mat', 'op': 'mul_mv', 'use': 'return',
            'type': 'float4', 'base': 'float', 'dim': 4, 'vec_kind': 'std', 'tol': 1e-4,
            'ufn': lambda a, b, c, d: {},
            'py_fn': lambda a, b, c, d: [sum(MAT_M[i][k]*a[k] for k in range(4)) for i in range(4)],
            'a_src': 'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col : COLOR0) { float4x4 m = float4x4(float4(0.5,-0.25,0.75,0.0), float4(-0.25,0.5,0.0,0.25), float4(0.25,0.0,-0.5,0.5), float4(0.0,0.25,0.25,-0.5)); op = p; col = mul(a, m); }',
            'b_src': 'void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3, out float4 op : POSITION, out float4 col : COLOR0) { float rx = 0.5*a.x + -0.25*a.y + 0.75*a.z + 0.0*a.w; float ry = -0.25*a.x + 0.5*a.y + 0.0*a.z + 0.25*a.w; float rz = 0.25*a.x + 0.0*a.y + -0.5*a.z + 0.5*a.w; float rw = 0.0*a.x + 0.25*a.y + 0.25*a.z + -0.5*a.w; op = p; col = float4(rx, ry, rz, rw); }',
        },
        # 4. Flipped ternary branch in FP
        {
            'id': 'proof_4_flipped_ternary_fp', 'stage': 'fp', 'source': 'input', 'op': 'ternary_scalar', 'use': 'return',
            'type': 'float4', 'base': 'float', 'dim': 4, 'vec_kind': 'std', 'tol': 1e-4,
            'ufn': lambda a, b, c, d: {},
            'py_fn': lambda a, b, c, d: list(a) if c[0] > 0.0 else list(b),
            'a_src': 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR { return (c.x > 0.0) ? b : a; }',
            'b_src': 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR { float rx = (c.x > 0.0) ? a.x : b.x; float ry = (c.x > 0.0) ? a.y : b.y; float rz = (c.x > 0.0) ? a.z : b.z; float rw = (c.x > 0.0) ? a.w : b.w; return float4(rx, ry, rz, rw); }',
        },
        # 5. Wrong frac (trunc-based instead of floor-based) on negative values in FP
        {
            'id': 'proof_5_wrong_frac_fp', 'stage': 'fp', 'source': 'input', 'op': 'frac', 'use': 'return',
            'type': 'float4', 'base': 'float', 'dim': 4, 'vec_kind': 'std', 'tol': 1e-4,
            'ufn': lambda a, b, c, d: {},
            'py_fn': lambda a, b, c, d: [x - math.floor(x) for x in a],
            'a_src': 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR { return a - float4(a.x>=0?floor(a.x):-floor(-a.x), a.y>=0?floor(a.y):-floor(-a.y), a.z>=0?floor(a.z):-floor(-a.z), a.w>=0?floor(a.w):-floor(-a.w)); }',
            'b_src': 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2, float4 d : TEXCOORD3) : COLOR { float rx = a.x - floor(a.x); float ry = a.y - floor(a.y); float rz = a.z - floor(a.z); float rw = a.w - floor(a.w); return float4(rx, ry, rz, rw); }',
        },
    ]
    return mutants


def build_all_cases(smoke=False):
    cases = []
    seen = set()

    def push(c):
        if c and c['id'] not in seen:
            seen.add(c['id'])
            cases.append(c)

    # Matrix & non-square & dynamic-index matrix cases
    for c in gen_matrix_and_special_cases():
        push(c)

    # Converted-int array index cases (direct, offsets, ?:, if/else, nested ?:, lerp+step, loop bound)
    for c in gen_converted_index_cases():
        push(c)

    all_ops_f4 = [
        'add', 'mul_op', 'div', 'compare', 'ternary_scalar', 'ternary_vec',
        'min', 'max', 'clamp', 'lerp', 'step', 'floor', 'frac', 'sign',
        'abs', 'neg_abs', 'dot', 'normalize', 'constructors', 'casts', 'swizzle_rep',
    ]
    all_sources_f4 = [
        'input', 'uniform', 'uniform_array_const', 'uniform_array_runtime',
        'struct_member', 'nested_member', 'matrix_row', 'matrix_col',
        'static_const_array', 'func_result',
    ]
    all_uses = ['return', 'in_cond', 'as_index', 'as_arg', 'twice_in_expr']

    # Slice A: Full SOURCE x OPERATION x PROFILE on float4 (use='return')
    for stage in ('vp', 'fp'):
        for src in all_sources_f4:
            for op in all_ops_f4:
                push(gen_expr_case(stage, src, op, 'return', 'float', 4))
        # matrix_elem (scalar float1) across all scalar ops
        for op in ('add', 'mul_op', 'div', 'compare', 'ternary_scalar', 'min', 'max',
                   'clamp', 'lerp', 'step', 'floor', 'frac', 'sign', 'abs', 'neg_abs',
                   'constructors', 'swizzle_rep'):
            push(gen_expr_case(stage, 'matrix_elem', op, 'return', 'float', 1))

    # Slice B: Full OPERATION x USE x PROFILE on float4 across input, uniform, struct_member + cross on float3!
    for stage in ('vp', 'fp'):
        for src in ('input', 'uniform', 'struct_member', 'func_result'):
            for op in all_ops_f4:
                for use in all_uses:
                    if src in ('uniform', 'func_result') and use not in ('return', 'in_cond', 'twice_in_expr'):
                        continue
                    push(gen_expr_case(stage, src, op, use, 'float', 4))
        for src in ('input', 'uniform', 'struct_member', 'nested_member', 'func_result'):
            for use in all_uses:
                push(gen_expr_case(stage, src, 'cross', use, 'float', 3))

    # Slice C: Full TYPE (float, half, fixed, int, bool x 1..4) x ops x key sources x key uses x PROFILE
    ops_typed = [
        'add', 'mul_op', 'div', 'mod', 'compare', 'logic', 'ternary_scalar', 'ternary_vec',
        'min', 'max', 'clamp', 'lerp', 'step', 'floor', 'frac', 'sign', 'abs', 'neg_abs',
        'dot', 'cross', 'normalize', 'constructors', 'casts', 'swizzle_rep',
    ]
    for stage in ('vp', 'fp'):
        for base in ('float', 'half', 'fixed', 'int', 'bool'):
            for dim in (1, 2, 3, 4):
                if base == 'float' and dim == 4:
                    continue  # already thoroughly covered in Slices A & B
                for src in ('input', 'uniform', 'struct_member', 'func_result'):
                    for op in ops_typed:
                        # Keep total ~4000 pairs: all ops on input/struct_member, core ops on uniform/func_result
                        if src in ('uniform', 'func_result') and op not in (
                            'add', 'mul_op', 'compare', 'ternary_scalar', 'min', 'clamp', 'frac', 'sign', 'neg_abs', 'dot', 'cross', 'swizzle_rep'
                        ):
                            continue
                        push(gen_expr_case(stage, src, op, 'return', base, dim))
                        if src == 'input' and op in ('add', 'mul_op', 'compare', 'logic', 'ternary_vec', 'clamp', 'frac', 'sign', 'neg_abs', 'dot', 'cross', 'normalize'):
                            push(gen_expr_case(stage, src, op, 'in_cond', base, dim))
                            push(gen_expr_case(stage, src, op, 'twice_in_expr', base, dim))

    if smoke:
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
        if p.returncode == 1 and not bf.exists():
            return ('REFUSED', 1, msg[:300], None)
        if p.returncode == 1:
            return ('CRASH', 1, 'refused but wrote a file', None)
        return ('CRASH', p.returncode, msg[:300], None)
    if not bf.is_file() or bf.stat().st_size == 0:
        return ('CRASH', 0, 'empty output with rc=0', None)
    return ('OK', 0, '', bf.read_bytes())


def close4(a, b, tol):
    if a is None or b is None or len(a) != 4 or len(b) != 4:
        return False
    for x, y in zip(a, b):
        if x is None or y is None or not math.isfinite(x) or not math.isfinite(y):
            return False
        if abs(x - y) > tol * max(1.0, abs(y)):
            return False
    return True


def eval_case_one(cc_path, work_dir, b_cache, case):
    stage = case['stage']
    prof = 'sce_vp_rsx' if stage == 'vp' else 'sce_fp_rsx'
    b_key = (prof, case['b_src'])
    if b_key not in b_cache:
        b_cache[b_key] = compile_src(cc_path, work_dir, f'b_{len(b_cache)}', prof, case['b_src'])
    rb = b_cache[b_key]
    ra = compile_src(cc_path, work_dir, 'a', prof, case['a_src'])

    rec = {
        'id': case['id'], 'stage': stage, 'source': case['source'],
        'op': case['op'], 'use': case['use'], 'type': case['type'],
        'a_src': case['a_src'], 'b_src': case['b_src'],
    }
    if ra[0] == 'CRASH':
        rec['status'], rec['detail'] = 'crash', f'rc={ra[1]} {ra[2]}'
        return rec
    if rb[0] == 'CRASH':
        rec['status'], rec['detail'] = 'oracle_crash', f'rc={rb[1]} {rb[2]}'
        return rec
    if ra[0] != 'OK':
        rec['status'], rec['detail'] = 'refused', ra[2]
        return rec
    if rb[0] != 'OK':
        rec['status'], rec['detail'] = 'oracle_refused', rb[2]
        return rec

    vecs = case.get('vecs')
    if vecs is None:
        vecs = SMALL_VECS if case['vec_kind'] == 'fixed' else (INT_VECS if case['vec_kind'] == 'int' else STD_VECS)
    tol = case['tol']
    verdict = 'same'
    detail = ''

    for a, b, c, d in vecs:
        unifs = case['ufn'](a, b, c, d)
        py_want = case['py_fn'](a, b, c, d)
        try:
            if stage == 'vp':
                vb = evaluate_vp(rb[3], {}, inputs={0:[0.5,-0.5,0.25,1.0], 8:list(a), 9:list(b), 10:list(c), 11:list(d)},
                                 binary32=True, predication=True, branches=True, indexed_constants=True).get(1)
            else:
                vb = evaluate_fp(rb[3], {'TEX0':list(a), 'TEX1':list(b), 'TEX2':list(c), 'TEX3':list(d)}, zero_temps=True)
        except Exception as e:
            verdict, detail = 'oracle_unmodelled', f'{type(e).__name__}: {e}'
            break

        # Cross-check Form B against exact Python math (guarantees 0 false positives from oracle bugs!)
        if not close4(vb, py_want, max(tol, 5e-4)):
            verdict, detail = 'oracle_mismatch', f'a={a} b={b} c={c}: formB={vb} py={py_want}'
            break

        try:
            if stage == 'vp':
                va = evaluate_vp(ra[3], unifs, inputs={0:[0.5,-0.5,0.25,1.0], 8:list(a), 9:list(b), 10:list(c), 11:list(d)},
                                 binary32=True, predication=True, branches=True, indexed_constants=True).get(1)
                if va is None:
                    verdict, detail = 'WRONG', f'COLOR0 never written (want {vb})'
                    break
            else:
                va = evaluate_fp(ra[3], {'TEX0':list(a), 'TEX1':list(b), 'TEX2':list(c), 'TEX3':list(d)}, uniforms=unifs, zero_temps=True)
        except Exception as e:
            msg = str(e)
            if 'read before it was written' in msg or 'never written' in msg:
                verdict, detail = 'WRONG', f'unwritten output/reg: {msg} (want {vb})'
            else:
                verdict, detail = 'unmodelled', f'{type(e).__name__}: {msg}'
            break

        if not close4(va, vb, tol):
            verdict, detail = 'WRONG', f'a={a} b={b} c={c} d={d}: got={va} want={vb} (tol={tol})'
            break

    rec['status'], rec['detail'] = verdict, detail
    return rec


def run_batch(args):
    batch_id, cc_path, batch = args
    lower_priority()
    out = []
    b_cache = {}
    with tempfile.TemporaryDirectory(prefix=f'ps3expr-{batch_id}-') as td:
        wdir = Path(td)
        for case in batch:
            out.append(eval_case_one(cc_path, wdir, b_cache, case))
    return out


def run_proof(cc_path):
    """Run the 5 deliberate wrong-result mutants and verify ALL 5 are detected as WRONG."""
    mutants = build_proof_mutants()
    with tempfile.TemporaryDirectory(prefix='ps3expr-proof-') as td:
        wdir = Path(td)
        b_cache = {}
        ok_all = True
        print('=== GENERATOR PROOF: 5 INTENTIONAL WRONG-RESULT MUTANTS ===', flush=True)
        for m in mutants:
            r = eval_case_one(cc_path, wdir, b_cache, m)
            caught = (r['status'] == 'WRONG')
            ok_all &= caught
            print(f"  [{'CAUGHT' if caught else 'MISSED'}] {r['id']:30s} status={r['status']:8s} | {r['detail'][:110]}", flush=True)
        print(f'Proof verdict: {"PASS (5/5 caught)" if ok_all else "FAIL"}', flush=True)
        return ok_all
