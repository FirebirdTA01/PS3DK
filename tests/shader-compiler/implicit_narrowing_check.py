#!/usr/bin/env python3
"""Implicit casts to a shorter vector: kept components, warning C7011, overloads.

The overload cases are measured on the established compiler (ranking, ties,
C1101).  The value cases cover every place where such a cast can stand and
compare with values computed here.
"""
import math
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

TAG_VAL = {"A": 11.0, "B": 22.0, "C": 33.0}

# (name, stages, funcs, params, call, expected_win_or_None, expected_c7011_substrings)
# expected_win == None means C1101 ambiguous refusal (exact exit 1).
OVERLOAD_CASES = [
    # 1. Exact ratio: k lossy (float->half) vs 1 dropped lane
    ("R_1loss_f2h_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, half b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x)", "A", []),
    ("R_2loss_f2h_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, half b, half c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("R_3loss_f2h_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, half b, half c, half d){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c, float d){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y, t.z)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("R_4loss_f2h_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, half b, half c, half d, half e){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c, float d, float e){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y, t.z, t.w)", "B", ['C7011: implicit cast from "float3" to "float2"']),

    # 2. Exact ratio: k lossy (float->int) vs 1 dropped lane
    ("R_1loss_f2i_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, int b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x)", "A", []),
    ("R_2loss_f2i_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, int b, int c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("R_3loss_f2i_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, int b, int c, int d){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c, float d){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y, t.z)", "B", ['C7011: implicit cast from "float3" to "float2"']),

    # 3. Exact ratio: k lossy (float->fixed) vs 1 dropped lane
    ("R_1loss_f2fx_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, fixed b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x)", "A", []),
    ("R_2loss_f2fx_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, fixed b, fixed c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("R_3loss_f2fx_vs_1drop", ("fp", "vp"),
     "float4 f(float3 a, fixed b, fixed c, fixed d){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c, float d){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y, t.z)", "B", ['C7011: implicit cast from "float3" to "float2"']),

    # 4. Exact ratio: k lossy vs 2 or 3 dropped lanes
    ("R_2loss_f2h_vs_2drop", ("fp", "vp"),
     "float4 f(float4 a, half b, half c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y)", "B", ['C7011: implicit cast from "float4" to "float2"']),
    ("R_3loss_f2h_vs_2drop", ("fp", "vp"),
     "float4 f(float4 a, half b, half c, half d){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, float c, float d){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y, t.z)", "B", ['C7011: implicit cast from "float4" to "float2"']),
    ("R_4loss_f2h_vs_3drop", ("fp", "vp"),
     "float4 f(float4 a, half b, half c, half d, half e){return float4(11,0,0,1);}\nfloat4 f(float a, float b, float c, float d, float e){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y, t.z, t.w)", "B", ['C7011: implicit cast from "float4" to "float"']),
    ("R_2loss_f2h_vs_3drop", ("fp", "vp"),
     "float4 f(float4 a, half b, half c){return float4(11,0,0,1);}\nfloat4 f(float a, float b, float c){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x, t.y)", "B", ['C7011: implicit cast from "float4" to "float"']),

    # 5. 1 dropped + k kept/lossy vs 2 dropped
    ("R_1drop1kept_vs_2drop", ("fp", "vp"),
     "float4 f(float3 a, float b){return float4(11,0,0,1);}\nfloat4 f(float2 a, half b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, half4 t:TEXCOORD1", "f(a, t.x)", "B", ['C7011: implicit cast from "float4" to "float2"']),
    ("R_1drop2kept_vs_2drop", ("fp", "vp"),
     "float4 f(float3 a, float b, float c){return float4(11,0,0,1);}\nfloat4 f(float2 a, half b, half c){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, half4 t:TEXCOORD1", "f(a, t.x, t.y)", "B", ['C7011: implicit cast from "float4" to "float2"']),
    ("R_1drop4kept_vs_2drop", ("fp", "vp"),
     "float4 f(float3 a, float b, float c, float d, float e){return float4(11,0,0,1);}\nfloat4 f(float2 a, half b, half c, half d, half e){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, half4 t:TEXCOORD1", "f(a, t.x, t.y, t.z, t.w)", "B", ['C7011: implicit cast from "float4" to "float2"']),
    ("R_1drop1loss_vs_2drop", ("fp", "vp"),
     "float4 f(float3 a, half b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 t:TEXCOORD1", "f(a, t.x)", "B", ['C7011: implicit cast from "float4" to "float2"']),

    # 6. Fewest narrowed args vs dropped lanes vs scalar conversions
    ("Q1a_1arg2lanes_vs_2arg2lanes", ("fp", "vp"),
     "float4 f(float a, float3 b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float2 b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float3 b:TEXCOORD1", "f(a, b)", "A", ['C7011: implicit cast from "float3" to "float"']),
    ("Q1b_1arg3lanes_vs_2arg2lanes", ("fp", "vp"),
     "float4 f(float a, float4 b){return float4(11,0,0,1);}\nfloat4 f(float3 a, float3 b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 b:TEXCOORD1", "f(a, b)", "A", ['C7011: implicit cast from "float4" to "float"']),
    ("Q1i_1arg3lanes_1loss_vs_2arg2lanes", ("fp", "vp"),
     "float4 f(float a, float4 b, half c){return float4(11,0,0,1);}\nfloat4 f(float3 a, float3 b, float c){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 b:TEXCOORD1, float c:TEXCOORD2", "f(a, b, c)", "B", ['C7011: implicit cast from "float4" to "float3"']),
    ("Q1j_1arg3lanes_2loss_vs_2arg2lanes", ("fp", "vp"),
     "float4 f(float a, float4 b, half c, half d){return float4(11,0,0,1);}\nfloat4 f(float3 a, float3 b, float c, float d){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float4 b:TEXCOORD1, float4 c:TEXCOORD2", "f(a, b, c.x, c.y)", "B", ['C7011: implicit cast from "float4" to "float3"']),
    ("Q1k_1arg2lanes_vs_1arg3lanes", ("fp", "vp"),
     "float4 f(float2 a){return float4(11,0,0,1);}\nfloat4 f(float a){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0", "f(a)", "A", ['C7011: implicit cast from "float4" to "float2"']),

    # 7. Scalar-type indifference on narrowed argument (C1101 ties and tie-breaks)
    ("Q4a_f3_to_f2_vs_h2", ("fp", "vp"),
     "float4 f(float2 a){return float4(11,0,0,1);}\nfloat4 f(half2 a){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0", "f(a)", None, []),
    ("Q4g_f3_to_f2_vs_i2", ("fp", "vp"),
     "float4 f(float2 a){return float4(11,0,0,1);}\nfloat4 f(int2 a){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0", "f(a)", None, []),
    ("Q4h_f3_to_f2_vs_b2", ("fp", "vp"),
     "float4 f(float2 a){return float4(11,0,0,1);}\nfloat4 f(bool2 a){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0", "f(a)", None, []),
    ("Q4e_f3h2_to_f2f2_vs_h2h2", ("fp", "vp"),
     "float4 f(float2 a, float2 b){return float4(11,0,0,1);}\nfloat4 f(half2 a, half2 b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, half2 b:TEXCOORD1", "f(a, b)", "B", ['C7011: implicit cast from "float3" to "half2"']),
    ("Q4i_f3f2_to_f2f2_vs_h2h2", ("fp", "vp"),
     "float4 f(float2 a, float2 b){return float4(11,0,0,1);}\nfloat4 f(half2 a, half2 b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float2 b:TEXCOORD1", "f(a, b)", "A", ['C7011: implicit cast from "float3" to "float2"']),

    # 8. Broadcast (smear) vs narrowing
    ("Q5a_f3f1_to_f3f3_vs_f1f1", ("fp", "vp"),
     "float4 f(float3 a, float3 b){return float4(11,0,0,1);}\nfloat4 f(float a, float b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1", "f(a, b)", "A", []),
    ("Q5c_f4f1_to_f3f3_vs_f2f2_vs_f1f1", ("fp", "vp"),
     "float4 f(float3 a, float3 b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float2 b){return float4(22,0,0,1);}\nfloat4 f(float a, float b){return float4(33,0,0,1);}",
     "float4 a:TEXCOORD0, float b:TEXCOORD1", "f(a, b)", "A", ['C7011: implicit cast from "float4" to "float3"']),
    ("Q5f_f2f1_to_h2h2_vs_f1f1", ("fp", "vp"),
     "float4 f(half2 a, half2 b){return float4(11,0,0,1);}\nfloat4 f(float a, float b){return float4(22,0,0,1);}",
     "float2 a:TEXCOORD0, float b:TEXCOORD1", "f(a, b)", "B", ['C7011: implicit cast from "float2" to "float"']),
    ("Q5g_f4f1_to_f3f3_vs_f1f1", ("fp", "vp"),
     "float4 f(float3 a, float3 b){return float4(11,0,0,1);}\nfloat4 f(float a, float b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float b:TEXCOORD1", "f(a, b)", "A", ['C7011: implicit cast from "float4" to "float3"']),

    # 9. Symmetry
    ("Q6a_sym_f3f3_to_f2f3_vs_f3f2", ("fp", "vp"),
     "float4 f(float2 a, float3 b){return float4(11,0,0,1);}\nfloat4 f(float3 a, float2 b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float3 b:TEXCOORD1", "f(a, b)", None, []),

    # 10. Fine-grained tie-breakers (T1..T12)
    ("T1_1loss1kept_vs_1drop", ("fp",),
     "float4 f(float3 a, half b, float c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, half c){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1, half c:TEXCOORD2", "f(a,b,c)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("T2_1loss1kept_vs_2drop", ("fp",),
     "float4 f(float4 a, half b, float c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, half c){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float b:TEXCOORD1, half c:TEXCOORD2", "f(a,b,c)", "A", []),
    ("T3_1loss1kept_vs_3drop", ("fp",),
     "float4 f(float4 a, half b, float c){return float4(11,0,0,1);}\nfloat4 f(float a, float b, half c){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float b:TEXCOORD1, half c:TEXCOORD2", "f(a,b,c)", "A", []),
    ("T4_1loss2kept_vs_1drop", ("fp",),
     "float4 f(float3 a, half b, float c, float d){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, half c, half d){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1, half2 c:TEXCOORD2", "f(a,b,c.x,c.y)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("T5_1loss4kept_vs_1drop", ("fp",),
     "float4 f(float3 a, half b, float c, float d, float e, float g){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, half c, half d, half e, half g){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1, half4 c:TEXCOORD2", "f(a,b,c.x,c.y,c.z,c.w)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("T6_Q5d_f4f1_f2f2_vs_f1f1", ("fp",),
     "float4 f(float2 a, float2 b){return float4(11,0,0,1);}\nfloat4 f(float a, float b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float b:TEXCOORD1", "f(a,b)", "B", ['C7011: implicit cast from "float4" to "float"']),
    ("T7_Q5e_f3f1_f2f2_vs_f1f1", ("fp",),
     "float4 f(float2 a, float2 b){return float4(11,0,0,1);}\nfloat4 f(float a, float b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1", "f(a,b)", "B", ['C7011: implicit cast from "float3" to "float"']),
    ("T8_f4f1_f3f3_vs_f2f2", ("fp",),
     "float4 f(float3 a, float3 b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float2 b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, float b:TEXCOORD1", "f(a,b)", "A", ['C7011: implicit cast from "float4" to "float3"']),
    ("T9_1loss_f2i_1kept_vs_1drop", ("fp",),
     "float4 f(float3 a, int b, float c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b, half c){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1, half c:TEXCOORD2", "f(a,b,c)", "B", ['C7011: implicit cast from "float3" to "float2"']),
    ("T10_1drop_fx2h_vs_2drop", ("fp",),
     "float4 f(float3 a, half b){return float4(11,0,0,1);}\nfloat4 f(float2 a, fixed b){return float4(22,0,0,1);}",
     "float4 a:TEXCOORD0, fixed b:TEXCOORD1", "f(a,b)", "B", ['C7011: implicit cast from "float4" to "float2"']),
    ("T11_1loss_smear_vs_1drop", ("fp",),
     "float4 f(float3 a, half2 b){return float4(11,0,0,1);}\nfloat4 f(float2 a, float b){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float b:TEXCOORD1", "f(a,b)", "A", []),
    ("T12_1arg2lanes_1loss_vs_2arg2lanes", ("fp",),
     "float4 f(float a, float3 b, half c){return float4(11,0,0,1);}\nfloat4 f(float2 a, float2 b, float c){return float4(22,0,0,1);}",
     "float3 a:TEXCOORD0, float3 b:TEXCOORD1, float c:TEXCOORD2", "f(a,b,c)", "B", ['C7011: implicit cast from "float3" to "float2"']),
]

# (name, declarations, body, value of (a, b), C7011 texts in any order)
# a is TEXCOORD0, b is TEXCOORD1.  The kept components are the first ones, and
# each implicit cast warns once, in functions that the entry reaches.
def cut(x):
    return float(math.trunc(x))


def warn(*pairs):
    return [f'C7011: implicit cast from "{x}" to "{y}"' for x, y in pairs]


F32, F42, F43, F21 = ("float3", "float2"), ("float4", "float2"), ("float4", "float3"), ("float2", "float")
VALUE_CASES = [
    ("arg", "float g1(float v){return v;} float2 g2(float2 v){return v;} float3 g3(float3 v){return v;}",
     "float s = g1(a); float2 v2 = g2(a); float3 v3 = g3(a); return float4(s, v2.y, v3.z, v2.x + v3.y);",
     lambda a, b: [a[0], a[1], a[2], a[0] + a[1]], warn(("float4", "float"), F42, F43)),
    ("arg_int_bool", "float2 gi(int2 v){return float2(v.x, v.y);} float2 gb(bool2 v){return float2(v.x ? 1 : 0, v.y ? 1 : 0);}",
     "return float4(gi(a), gb(a));",
     lambda a, b: [cut(a[0]), cut(a[1]), float(a[0] != 0), float(a[1] != 0)], warn(("float4", "int2"), ("float4", "bool2"))),
    ("each_call_warns", "float g(float v){return v;}", "return float4(g(a.xy), g(a.zw), g(a.yzw), 1);",
     lambda a, b: [a[0], a[2], a[1], 1], warn(F21, F21, ("float3", "float"))),
    ("helper_called_twice", "float g(float2 v){float r; r = v; return r;}", "return float4(g(a.xy), g(a.zw), 0, 1);",
     lambda a, b: [a[0], a[2], 0, 1], warn(F21)),
    ("unused_function", "float2 g(float3 v){return v;}", "return a;", lambda a, b: a, []),
    ("explicit_cast", "", "return float4((float2)a, (float2)b.zyx);", lambda a, b: [a[0], a[1], b[2], b[1]], []),
    ("init", "", "float2 r = a; float s = b.zw; return float4(r, s, 1);",
     lambda a, b: [a[0], a[1], b[2], 1], warn(F42, F21)),
    ("static_const", "static const float2 k = float4(1, 2, 3, 4);", "return float4(k, a.xy);",
     lambda a, b: [1, 2, a[0], a[1]], warn(F42)),
    ("bool_compare", "", "bool3 x = (bool3)a.xyz; bool2 y = (bool2)b.xy; bool2 r = x == y; return float4(r, 0, 1);",
     lambda a, b: [float((a[0] != 0) == (b[0] != 0)), float((a[1] != 0) == (b[1] != 0)), 0, 1], warn(("bool3", "bool2"))),
    ("prototype_default_int2_long", "int2 f(int2 x = float3(1.75, 0, 3.5)); int2 g(){return f();} int2 f(int2 x){return x;}",
     "return float4(g(), 0, 1);", lambda a, b: [1, 0, 0, 1], warn(("float3", "int2"))),
    ("prototype_default_int2", "int2 f(int2 x = float2(1.75, 0)); int2 g(){return f();} int2 f(int2 x){return x;}",
     "return float4(g(), 0, 1);", lambda a, b: [1, 0, 0, 1], []),
    ("prototype_default_bool2_long", "bool2 f(bool2 x = float3(1.75, 0, 3.5)); bool2 g(){return f();} bool2 f(bool2 x){return x;}",
     "return float4(g(), 0, 1);", lambda a, b: [1, 0, 0, 1], warn(("float3", "bool2"))),
    ("prototype_default_bool2", "bool2 f(bool2 x = float2(1.75, 0)); bool2 g(){return f();} bool2 f(bool2 x){return x;}",
     "return float4(g(), 0, 1);", lambda a, b: [1, 0, 0, 1], []),
    ("prototype_default_bool", "bool f(bool x = 1.75); bool g(){return f();} bool f(bool x){return x;}",
     "return float4(g(), 0, 0, 1);", lambda a, b: [1, 0, 0, 1], []),
    ("prototype_default_differs", "int2 f(int2 x = float2(1.75, 0)); int2 g(){return f();} int2 f(int2 x = int2(5, 6)){return x;}",
     "return float4(g(), f());", lambda a, b: [1, 0, 5, 6], []),
    ("prototype_default_differs_bool", "bool2 f(bool2 x = float3(1.75, 0, 3.5)); bool2 g(){return f();} "
     "bool2 f(bool2 x = bool2(0, 1)){return x;}",
     "return float4(g(), f());", lambda a, b: [1, 0, 0, 1], warn(("float3", "bool2"))),
    ("default", "float2 f(float2 x = float3(2, 3, 4)){return x;}", "return float4(f(), f(a.xy));",
     lambda a, b: [2, 3, a[0], a[1]], warn(F32)),
    ("default_scalar_bool", "float f(float x = float3(2, 3, 4)){return x;} float g(bool x = float2(2.5, 0)){return x;}",
     "return float4(f(), g(), 0, 1);", lambda a, b: [2, 1, 0, 1], warn(("float3", "float"), ("float2", "bool"))),
    ("prototype_default", "float2 f(float2 x = float3(2, 3, 4)); float2 g(){return f();} float2 f(float2 x){return x;}",
     "return float4(g(), a.xy);", lambda a, b: [2, 3, a[0], a[1]], warn(F32)),
    ("prototype_default_unused", "float2 f(float2 x = float3(2, 3, 4)); float2 f(float2 x){return x;}",
     "return float4(f(a.xy), 0, 1);", lambda a, b: [a[0], a[1], 0, 1], []),
    ("prototype_default_nested_unused",
     "float2 f(float2 x = min(float3(2, 3, 4), float2(1, 9))); float2 f(float2 x){return x;}",
     "return float4(f(a.xy), 0, 1);", lambda a, b: [a[0], a[1], 0, 1], []),
    ("prototype_default_replaced", "float2 f(float2 x = float3(2, 3, 4)); float2 f(float2 x = float2(5, 6)){return x;}",
     "return float4(f(), 0, 1);", lambda a, b: [5, 6, 0, 1], []),
    ("assign", "", "float2 r; float3 q; r = a.wzy; q = b; return float4(r, q.z, q.x);",
     lambda a, b: [a[3], a[2], b[2], b[0]], warn(F32, F43)),
    ("assign_int", "", "int2 r; r = a.wzy; return float4(r, 0, 1);",
     lambda a, b: [cut(a[3]), cut(a[2]), 0, 1], warn(("float3", "int2"))),
    ("assign_bool", "", "bool2 r; r = a.wzy; return float4(r.x ? 1 : 2, r.y ? 1 : 2, 0, 1);",
     lambda a, b: [1 if a[3] else 2, 1 if a[2] else 2, 0, 1], warn(("float3", "bool2"))),
    ("assign_chain", "", "float2 r; float3 q; r = q = a.wzyx; return float4(r, q.z, 1);",
     lambda a, b: [a[3], a[2], a[1], 1], warn(F43, F32)),
    ("assign_member", "struct S {float2 u; float v;};", "S s; s.u = a.zyx; s.v = b.wz; return float4(s.u, s.v, 1);",
     lambda a, b: [a[2], a[1], b[3], 1], warn(F32, F21)),
    ("assign_element", "", "float2 r[2]; r[0] = a.xyz; r[1] = b; return float4(r[0], r[1]);",
     lambda a, b: [a[0], a[1], b[0], b[1]], warn(F32, F42)),
    ("assign_matrix_row", "", "float2x2 r; r[0] = a.xyz; r[1] = b.wzyx; return float4(r[0], r[1]);",
     lambda a, b: [a[0], a[1], b[3], b[2]], warn(F32, F42)),
    ("assign_swizzle", "", "float4 r = b; r.wy = a.zyx; return r;",
     lambda a, b: [b[0], a[1], b[2], a[2]], warn(F32)),
    ("assign_branches", "", "float2 r; if (a.x > 0) r = a; else r = b.wzy; return float4(r, 0, 1);",
     lambda a, b: ([a[0], a[1]] if a[0] > 0 else [b[3], b[2]]) + [0, 1], warn(F42, F32)),
    ("assign_loop", "", "float2 r = 0; for (int i = 0; i < 3; i++) r += a.xyz; return float4(r, 0, 1);",
     lambda a, b: [3 * a[0], 3 * a[1], 0, 1], warn(F32)),
    ("assign_side_effect_once", "", "float3 q = a.xyz; float2 r; r = q++; return float4(r, q.xy);",
     lambda a, b: [a[0], a[1], a[0] + 1, a[1] + 1], warn(F32)),
    ("return", "float2 g(float4 v){if (v.x > 0) return v; return v.wzy;}", "return float4(g(a), 0, 1);",
     lambda a, b: ([a[0], a[1]] if a[0] > 0 else [a[3], a[2]]) + [0, 1], warn(F42, F32)),
    ("return_bool", "bool g(float2 v){return v;}", "return g(a.zw) ? a : b;",
     lambda a, b: a if a[2] else b, warn(("float2", "bool"))),
    ("return_bool_as_number", "bool g(float v){return v;} bool2 h(float3 v){return v;} bool k(){return 2.5;}",
     "return float4(g(a.x), h(a.wzy), k());",
     lambda a, b: [float(a[0] != 0), float(a[3] != 0), float(a[2] != 0), 1], warn(("float3", "bool2"))),
    ("compound_half", "", "half2 r = (half2)a.xy; r *= b; return float4(r, 0, 1);",
     lambda a, b: [a[0] * b[0], a[1] * b[1], 0, 1], warn(F42)),
    ("compound_scalar", "", "int r = 3; half s = 2; r *= b.xy; s += a.wz; return float4(r, s, 0, 1);",
     lambda a, b: [cut(3 * b[0]), 2 + a[3], 0, 1], warn(("float2", "int"), ("float2", "half"))),
    ("return_int", "int2 g(float3 v){return v;}", "return float4(g(a.wzy), 0, 1);",
     lambda a, b: [cut(a[3]), cut(a[2]), 0, 1], warn(("float3", "int2"))),
    ("add", "", "return float4(a.xyz + b.wz, b.wz - a.xyz);",
     lambda a, b: [a[0] + b[3], a[1] + b[2], b[3] - a[0], b[2] - a[1]], warn(F32, F32)),
    ("multiply_nested", "", "return float4(a.xyz * b.wz * a, 0, 1);",
     lambda a, b: [a[0] * b[3] * a[0], a[1] * b[2] * a[1], 0, 1], warn(F32, F42)),
    ("add_int", "", "int4 i = (int4)a; return float4(i + b.xyz, 1);",
     lambda a, b: [cut(a[0]) + b[0], cut(a[1]) + b[1], cut(a[2]) + b[2], 1], warn(("int4", "float3"))),
    ("compare", "", "bool2 r = a.xyz < b.wz; return float4(r.x ? 1 : 0, r.y ? 1 : 0, 0, 1);",
     lambda a, b: [float(a[0] < b[3]), float(a[1] < b[2]), 0, 1], warn(F32)),
    ("logical_and", "", "bool2 r = a.xy && b; return float4(r.x ? 1 : 0, r.y ? 1 : 0, 0, 1);",
     lambda a, b: [float(a[0] != 0 and b[0] != 0), float(a[1] != 0 and b[1] != 0), 0, 1], warn(("float4", "bool2"))),
]
# Still refused, as by the established compiler.
REFUSED = [
    ("bool_compare_int", "bool3 x = (bool3)a.xyz; int2 y = (int2)b.xy; bool2 r = x < y; return float4(r, 0, 1);"),
    ("bool_compare_float", "bool3 x = (bool3)a.xyz; float2 y = (float2)b.xy; bool2 r = x == y; return float4(r, 0, 1);"),
    ("bool_compare_half_left", "half3 x = (half3)a.xyz; bool2 y = (bool2)b.xy; bool2 r = x != y; return float4(r, 0, 1);"),
    ("bool_compare_right", "bool2 x = (bool2)a.xy; float3 y = (float3)b.xyz; bool2 r = x >= y; return float4(r, 0, 1);"),
    ("logical_left_longer", "bool2 r = a.xyz && b.xy; return r.x ? a : b;"),
    ("bitwise", "int2 r = (int3)a.xyz & (int2)b.xy; return float4(r, 0, 1);"),
    ("select_arms", "float2 r = a.x > 0 ? a.xyz : b.xy; return float4(r, 0, 1);"),
    ("condition", "if (a.xy) return a; return b;"),
]


def refusal_status(rc, label):
    if rc == 124:
        raise AssertionError(f"{label}: compiler timed out (124); a timeout is not a refusal")
    if rc < 0 or rc >= 128:
        raise AssertionError(f"{label}: compiler died on signal/crash ({rc}); a crash is not a refusal")
    if rc != 1:
        raise AssertionError(f"{label}: expected refusal exit 1, got {rc}")


def eval_stage(stage, blob, vec):
    if stage == "fp":
        return fp_eval.evaluate(blob, {"TEX0": list(vec), "TEX1": [0.25, -0.5, 0.75, 1.0], "TEX2": [0.5, 0.25, -0.25, 1.0]})
    return vp_eval.evaluate(
        blob, {},
        inputs={8: list(vec), 9: [0.25, -0.5, 0.75, 1.0], 10: [0.5, 0.25, -0.25, 1.0]},
        binary32=True, predication=True,
    ).get(0)


def eval_values(stage, blob, a, b):
    if stage == "fp":
        return fp_eval.evaluate(blob, {"TEX0": list(a), "TEX1": list(b)})
    return vp_eval.evaluate(blob, {}, inputs={8: list(a), 9: list(b)}, binary32=True, predication=True).get(0)


def main():
    if len(sys.argv) != 2:
        print("usage: implicit_narrowing_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    assert fp_eval.self_test()
    vp_eval.predication_selftest()

    passed = 0
    failed = 0
    with tempfile.TemporaryDirectory(prefix="implicit_narrow_src_") as td:
        tdp = pathlib.Path(td)

        for name, stages, funcs, params, call, expected_win, expected_warns in OVERLOAD_CASES:
            for st in stages:
                prof = "sce_fp_rsx" if st == "fp" else "sce_vp_rsx"
                sem = "COLOR" if st == "fp" else "POSITION"
                cg = tdp / f"{name}_{st}.cg"
                outp = tdp / f"{name}_{st}.bin"
                cg.write_text(f"{funcs}\nfloat4 main({params}) : {sem} {{ return {call}; }}\n", encoding="ascii")
                r = subprocess.run(
                    [compiler, "-p", prof, "--emit-container", str(outp), str(cg)],
                    capture_output=True, text=True, timeout=30,
                )
                if expected_win is None:
                    try:
                        refusal_status(r.returncode, f"{name}_{st}")
                        if outp.exists():
                            raise AssertionError(f"{name}_{st}: refused compile left container behind")
                        if "ambiguous overloaded function" not in r.stderr:
                            raise AssertionError(f"{name}_{st}: expected C1101 ambiguity, got: {r.stderr.strip()}")
                        passed += 1
                    except AssertionError as exc:
                        print(f"FAIL: {exc}", file=sys.stderr)
                        failed += 1
                    continue

                if r.returncode != 0 or not outp.is_file():
                    print(f"FAIL {name}_{st}: rc={r.returncode} err={r.stderr.strip()}", file=sys.stderr)
                    failed += 1
                    continue
                got = eval_stage(st, outp.read_bytes(), [1.5, -2.25, 3.75, -4.5])
                want_tag = TAG_VAL[expected_win]
                ok = got is not None and abs(got[0] - want_tag) < 1e-4
                if not ok:
                    print(f"FAIL {name}_{st}: got={got} expected tag {expected_win}({want_tag})", file=sys.stderr)
                    failed += 1
                    continue
                if expected_warns:
                    missing = [w for w in expected_warns if w not in r.stderr]
                    if missing:
                        print(f"FAIL {name}_{st}: missing warning(s) {missing}; stderr={r.stderr.strip()}", file=sys.stderr)
                        failed += 1
                        continue
                else:
                    if "C7011" in r.stderr:
                        print(f"FAIL {name}_{st}: unexpected C7011 warning; stderr={r.stderr.strip()}", file=sys.stderr)
                        failed += 1
                        continue
                passed += 1

        vectors = [([1.5, -2.25, 3.75, -4.5], [0.5, 0.25, -0.25, 1.0]),
                   ([-3.25, 0.0, 1.25, 0.0], [-2.5, 6.0, 3.0, -1.75]),
                   ([0.0, 2.75, 0.0, 4.25], [1.0, -1.0, 0.0, 0.0])]
        head = "float4 main(float4 a:TEXCOORD0, float4 b:TEXCOORD1)"
        for st in ("fp", "vp"):
            sem = "COLOR" if st == "fp" else "POSITION"
            for name, decls, body, value, warnings in VALUE_CASES:
                cg = tdp / f"{name}_{st}.cg"
                outp = tdp / f"{name}_{st}.bin"
                cg.write_text(f"{decls}\n{head} : {sem} {{ {body} }}\n", encoding="ascii")
                r = subprocess.run([compiler, "-p", f"sce_{st}_rsx", "--emit-container", str(outp), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                problem = None
                if r.returncode != 0 or not outp.is_file():
                    problem = f"rc={r.returncode} err={r.stderr.strip()}"
                elif sorted(re.findall(r"C7011[^\r\n]*", r.stderr)) != sorted(warnings):
                    problem = f"warnings {r.stderr.strip()!r}, expected {warnings}"
                for a, b in vectors if problem is None else ():
                    got = eval_values(st, outp.read_bytes(), a, b)
                    want = value(a, b)
                    if not got or not all(abs(g - w) <= 1e-3 for g, w in zip(got, want)):
                        problem = f"a={a} b={b} got={got} want={want}"
                        break
                if problem:
                    print(f"FAIL {name}_{st}: {problem}", file=sys.stderr)
                    failed += 1
                else:
                    passed += 1
            for name, body in REFUSED:
                cg = tdp / f"{name}_{st}.cg"
                outp = tdp / f"{name}_{st}.bin"
                cg.write_text(f"{head} : {sem} {{ {body} }}\n", encoding="ascii")
                r = subprocess.run([compiler, "-p", f"sce_{st}_rsx", "--emit-container", str(outp), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                if r.returncode == 1 and not outp.exists():
                    passed += 1
                else:
                    print(f"FAIL {name}_{st}: expected a refusal, rc={r.returncode}", file=sys.stderr)
                    failed += 1

    print(f"implicit-narrowing: {passed}/{passed + failed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
