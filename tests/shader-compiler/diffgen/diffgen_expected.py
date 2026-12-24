"""The values a write case must give, computed from its name and inputs.

Nothing here reads the generated shaders or shares code with write_cases.py: a
fault in a helper that builds both forms changes both of them, and only a value
from elsewhere shows it.
"""
import math

LANE = {"x": 0, "y": 1, "z": 2, "w": 3}
# The components each write names, by width: (if arm, else arm).
ONE = {1: ("x", "x"), 2: ("y", "x"), 3: ("z", "y"), 4: ("w", "y")}
# written components = components of c
SEVERAL = {2: (("xy", "yx"), ("xy", "yx")),
           3: (("xz", "zy"), ("yz", "xy")),
           4: (("xyz", "wzy"), ("yzw", "zyx"))}
OUTPUTS = ("out_param", "out_param_nosem", "out_struct_member", "out_struct_nosem", "out_struct_multi")


def convert(value, base):
    if base == "bool":
        return 1.0 if value > 0 else 0.0
    if base == "int":
        return float(math.trunc(value))
    return float(value)     # the inputs are exact in half and fixed too


def pad(v):
    """The four colour values shown for a vector of 1 to 4 components."""
    n = len(v)
    if n == 1:
        return [v[0], v[0] + 0.5, v[0] * 0.5, 0.25]
    return list(v) + [0.5, -0.25][:4 - n]


def mad(x, y, z):
    return [p * q + r for p, q, r in zip(x, y, z)]


def write(kind, base, v, second, c, other_arm):
    """One execution of the write statement on v (and second, when chained)."""
    n, arm = len(v), int(other_arm)
    scalar = {"int": 2.0, "bool": 1.0}.get(base, 0.5)
    if other_arm:
        scalar = 0.0 if base == "bool" else -scalar
    at = LANE[ONE[n][arm]]
    if kind == "whole":
        v[:] = [convert(-x if other_arm else x, base) for x in c[:n]]
    elif kind in ("one_comp", "two_sel"):
        v[at] = scalar
    elif kind == "sev_comp":
        to, source = SEVERAL[n][arm]
        for t, s in zip(to, source):
            v[LANE[t]] = convert(c[LANE[s]], base)
    elif kind == "compound":
        v[at] += (1.0 if base == "int" else 0.25) * (2 if other_arm else 1)
    elif kind == "increment":
        v[at] += 1.0
    elif kind == "chained":
        second[0] = scalar
        v[at] = scalar
    else:
        raise KeyError(kind)


def standard(case, a, b, c, d, count):
    kind, place, base, n = case["write"], case["place"], case["base"], case["dim"]
    v = [convert(x, base) for x in a[:n]]
    second = [convert(x, base) for x in c[:n]]
    taken = b[0] > 0
    if case["id"] == "vp__out_struct_member__whole__if_else__float4":
        return list(c) if taken else list(a)
    times = {"straight": 1, "in_helper": 1, "if": int(taken), "after_early_return": int(taken),
             "if_else": 1, "unrolled_loop": 3, "runtime_loop": count}[place]
    for _ in range(times):
        write(kind, base, v, second, c, place == "if_else" and not taken)
    returned = place == "after_early_return" and taken
    if case["target"] in OUTPUTS:
        return [x * y for x, y in zip(v, b)] if returned else v
    x, y = pad(v), pad(second)
    if kind == "chained":
        return [p + q for p, q in zip(x, y)] if returned else mad(x, b, y)
    return [p * q for p, q in zip(x, b)] if returned else mad(x, b, x)


def whole_struct(case, a, b, c, d, count):
    place, taken = case["place"], b[0] > 0
    if case["target"] == "out_struct_member":
        return [p + q for p, q in zip(a, c)] if place == "straight" or taken else list(a)
    x, y = list(a), list(c)
    if place in ("unrolled_loop", "runtime_loop"):
        for _ in range(3 if place == "unrolled_loop" else count):
            x, y = [p * 0.5 + q for p, q in zip(x, c)], [p * 0.5 + q for p, q in zip(y, d)]
    elif place in ("straight", "in_helper") or taken:
        x, y = [p + q for p, q in zip(a, c)], [q * 0.5 for q in c]
    elif place == "if_else":
        x, y = list(c), [p * 0.5 for p in a]
    if place == "after_early_return" and taken:
        return [p * q for p, q in zip(x, b)]
    return mad(x, y, x)


def w_is(v, w):
    return [v[0], v[1], v[2], w]


def twice(v, b):
    return mad(v, b, v)


def by_sign(x):
    return 1.0 if x >= 0 else -1.0


# Cases with a body of their own, by name without the stage.
SPECIAL = {
    "local__decl_init_struct__straight__float4":
        lambda a, b, c, d: [(p + r) * (r * 0.5) + (p + r) for p, r in zip(a, c)],
    "local__decl_init_lit__straight__int1": lambda a, b, c, d: [2.0, -2.0, a[0], 1.0],
    "local__decl_init__in_helper__int1":
        lambda a, b, c, d: [float(math.trunc(a[0])), float(math.trunc(a[1])), 0.0, 1.0],
    "local__decl_init__straight__uint1": lambda a, b, c, d: [1.0, a[1], a[2], 1.0],
    "exact_int__div_pos_neg__straight__int1": lambda a, b, c, d: [3.0, -3.0, a[2], 1.0],
    "exact_int__div_vec__straight__int4": lambda a, b, c, d: [3.0, -3.0, 1.0, -1.0],
    "exact_int__mod_pos_neg__straight__int1": lambda a, b, c, d: [1.0, -1.0, a[2], 1.0],
    "exact_int__mod_vec__straight__int4": lambda a, b, c, d: [1.0, -1.0, 1.0, -1.0],
    "exact_int__mod_dynamic__straight__int1": lambda a, b, c, d: [by_sign(a[0]), a[1], a[2], 1.0],
    "exact_int__div_dynamic__straight__int1": lambda a, b, c, d: [3 * by_sign(a[0]), a[1], a[2], 1.0],
    "postinc_val__local__straight__float4": lambda a, b, c, d: [a[3], a[3] + 1, a[0], a[1]],
    "preinc_val__local__straight__float4": lambda a, b, c, d: [a[3] + 1, a[3] + 1, a[0], a[1]],
    "postdec_val__local__straight__float4": lambda a, b, c, d: [a[3], a[3] - 1, a[0], a[1]],
    "predec_val__local__straight__float4": lambda a, b, c, d: [a[3] - 1, a[3] - 1, a[0], a[1]],
    "postinc_val__struct_member__straight__float4": lambda a, b, c, d: [a[3], a[3] + 1, a[0], a[1]],
    "preinc_val__struct_member__straight__float4": lambda a, b, c, d: [a[3] + 1, a[3] + 1, a[0], a[1]],
    "global_static_struct__one_comp__straight__float4": lambda a, b, c, d: twice(w_is(a, 0.5), b),
    "global_static_struct__one_comp__if__float4":
        lambda a, b, c, d: twice(w_is(a, 0.5) if b[0] > 0 else a, b),
    "global_static_struct__one_comp__in_helper__float4": lambda a, b, c, d: twice(w_is(a, 0.5), b),
    "global_static_struct__whole__in_helper__float4": lambda a, b, c, d: twice(c, b),
    "global_static_array__one_comp__in_helper__float4": lambda a, b, c, d: mad(w_is(a, 0.5), b, c),
    "struct_array__one_comp__straight__float4": lambda a, b, c, d: mad(w_is(a, 0.5), b, c),
    "struct_array__one_comp__if__float4":
        lambda a, b, c, d: mad(w_is(a, 0.5) if b[0] > 0 else a, b, c),
    "struct_array__whole_struct__straight__float4":
        lambda a, b, c, d: [(p + r) * q + r for p, q, r in zip(a, b, c)],
    "struct_with_array__one_comp__straight__float4": lambda a, b, c, d: mad(w_is(a, 0.5), b, c),
    "struct_with_array__one_comp__if__float4":
        lambda a, b, c, d: mad(w_is(a, 0.5) if b[0] > 0 else a, b, c),
    "helper_inout__swizzle1__straight__float4": lambda a, b, c, d: twice(w_is(a, a[3] + 0.5), b),
    "helper_out__swizzle1__straight__float4": lambda a, b, c, d: twice(w_is(a, 0.5), b),
    "helper_inout__swizzle2__straight__float4":
        lambda a, b, c, d: twice([a[0], a[1] + c[0], a[2], a[3] + c[1]], b),
    "helper_out__swizzle2__straight__float4": lambda a, b, c, d: twice([a[0], c[0], a[2], c[1]], b),
    "helper_inout__struct_member__straight__float4": lambda a, b, c, d: twice(w_is(a, a[3] + 0.5), b),
    "helper_out__struct_member__straight__float4": lambda a, b, c, d: twice(c, b),
    "helper_inout__struct_member_swz__straight__float4": lambda a, b, c, d: twice(w_is(a, a[3] + 0.5), b),
    "helper_inout__array_elem__straight__float4": lambda a, b, c, d: mad(w_is(a, a[3] + 0.5), b, c),
    "helper_out__array_elem__straight__float4": lambda a, b, c, d: mad(d, b, c),
    "helper_inout__array_elem_swz__straight__float4": lambda a, b, c, d: mad(w_is(a, a[3] + 0.5), b, c),
    "helper_inout__global_static__straight__float4": lambda a, b, c, d: twice(w_is(a, a[3] + 0.5), b),
    "helper_inout__global_static_swz__straight__float4": lambda a, b, c, d: twice(w_is(a, a[3] + 0.5), b),
    "ternary_struct__decl_init__straight__float4":
        lambda a, b, c, d: [p * r + (p if b[0] > 0 else r) for p, r in zip(a, c)],
    "chained_whole_vec__local__straight__float4": lambda a, b, c, d: twice(c, b),
    "chained_whole_struct__local__straight__float4": lambda a, b, c, d: mad(c, d, d),
    "matrix_elem__local__straight__float4": lambda a, b, c, d: mad(w_is(a, 0.5), b, c),
    "matrix_elem__local__if__float4":
        lambda a, b, c, d: mad(w_is(a, 0.5) if b[0] > 0 else a, b, c),
    "matrix_elem__compound__straight__float4": lambda a, b, c, d: mad(w_is(a, a[3] + 0.25), b, c),
    "bool_negate__local__straight__bool4":
        lambda a, b, c, d: twice([0.0 if x > 0 else 1.0 for x in a], b),
}


def expected_write(case, a, b, c, d, count):
    """The expected colour; KeyError for a case that has no expected values yet."""
    name = case["id"].split("__", 1)[1]
    if name in SPECIAL:
        return SPECIAL[name](a, b, c, d)
    if case["write"] == "decl_init":
        return pad([convert(x, case["base"]) for x in a[:case["dim"]]])
    if case["write"] == "whole_struct":
        return whole_struct(case, a, b, c, d, count)
    return standard(case, a, b, c, d, count)
