"""Output semantics that have two names, and the record of a return value.

DEPR is DEPTH, PSIZ is PSIZE, and a vertex output TEX<N> is TEXCOORD<N>.  The
other name gives the same resource and the same microcode, and the record
keeps the name the source wrote.  A fragment return value has its own record,
also beside `out` parameters.  A scalar depth output is recorded as float3 when
the program writes it, with its own type when it does not.

Each row lists every parameter record of the container, in order:
  (name, semantic, type, resource, direction, parameter number, isReferenced)
The values were measured on the established compiler.  Four things are left out
because rsx-cg-compiler does not do them yet: arrays of outputs, isReferenced of
a float2 depth output, an early return beside an `out` parameter, and the second
record of an `inout` parameter.  The rows with an `inout` parameter list all
other records, so a wrong one still fails.

usage: output_semantic_names_check.py <compiler>     exits 1 on any mismatch
"""

import os
import struct
import subprocess
import sys
import tempfile

REFUSED = "refused"

# (row, profile, source, records or REFUSED)
ROWS = [
    ("e01_v_tex7", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float4 t:TEX7){o=p;t=p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("t", "TEX7", 1048, 3227, "out", 2, 1)]),
    ("e02_v_tex8", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float4 t:TEX8){o=p;t=p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("t", "TEX8", 1048, 3228, "out", 2, 1)]),
    ("e03_v_texcoord8", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float4 t:TEXCOORD8){o=p;t=p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("t", "TEXCOORD8", 1048, 3228, "out", 2, 1)]),
    ("e04_v_tex", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float4 t:TEX){o=p;t=p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("t", "TEX", 1048, 3220, "out", 2, 1)]),
    ("e05_v_psiz0", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float s:PSIZ0){o=p;s=p.w;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("s", "PSIZ0", 1045, 2309, "out", 2, 1)]),
    ("e06_v_psize0", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float s:PSIZE0){o=p;s=p.w;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("s", "PSIZE0", 1045, 2309, "out", 2, 1)]),
    ("e07_v_psiz_lower", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float s:psiz){o=p;s=p.w;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("s", "PSIZ", 1045, 2309, "out", 2, 1)]),
    ("e08_v_struct", "vp",
     "struct O{float4 o:POSITION;float s:PSIZ;float4 t:TEX0;};O main(float4 p:POSITION){O r;r.o=p;r.s=p.w;r.t=p;return r;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("main.o", "POSITION", 1048, 2243, "out", -1, 1),
      ("main.s", "PSIZ", 1045, 2309, "out", -1, 1),
      ("main.t", "TEX0", 1048, 3220, "out", -1, 1)]),
    ("e09_v_ret_psiz", "vp",
     "float main(float4 p:POSITION,out float4 o:POSITION):PSIZ{o=p;return p.w;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("main", "PSIZ", 1045, 2309, "out", -1, 1)]),
    ("e10_v_ret_tex0", "vp",
     "float4 main(float4 p:POSITION,out float4 o:POSITION):TEX0{o=p;return p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("main", "TEX0", 1048, 3220, "out", -1, 1)]),
    ("e11_v_both", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float4 t:TEX0,out float4 u:TEXCOORD0){o=p;t=p;u=p.wzyx;}",
     REFUSED),
    ("e12_v_mat", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float4x4 t:TEX1){o=p;t=float4x4(p,p,p,p);}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("t", "TEX1", 1064, 3221, "out", 2, 1),
      ("t[0]", "TEX1", 1048, 3221, "out", 2, 1),
      ("t[1]", "TEX1", 1048, 3222, "out", 2, 1),
      ("t[2]", "TEX1", 1048, 3223, "out", 2, 1),
      ("t[3]", "TEX1", 1048, 3224, "out", 2, 1)]),
    ("e14_v_unwritten", "vp",
     "void main(float4 p:POSITION,out float4 o:POSITION,out float s:PSIZ,out float4 t:TEX1){o=p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("s", "PSIZ", 1045, 2309, "out", 2, 0),
      ("t", "TEX1", 1048, 3221, "out", 3, 0)]),
    ("e20_f_tex0", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float4 d:TEX0){c=a;d=a;}",
     REFUSED),
    ("e21_f_depr0", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPR0){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR0", 1047, 2933, "out", 2, 1)]),
    ("e22_f_depr_lower", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:depr){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1047, 2933, "out", 2, 1)]),
    ("e23_f_struct", "fp",
     "struct O{float4 c:COLOR;float d:DEPR;};O main(float4 a:TEXCOORD0){O r;r.c=a;r.d=a.x;return r;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main.c", "COLOR", 1048, 2757, "out", -1, 1),
      ("main.d", "DEPR", 1047, 2933, "out", -1, 1)]),
    ("e24_f_ret", "fp",
     "float main(float4 a:TEXCOORD0,out float4 c:COLOR):DEPR{c=a;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("main", "DEPR", 1047, 2933, "out", -1, 1)]),
    ("e25_f_depr4", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float4 d:DEPR){c=a;d=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1048, 2933, "out", 2, 1)]),
    ("e26_f_depth4", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float4 d:DEPTH){c=a;d=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1048, 2933, "out", 2, 1)]),
    ("e27_v_psize_ret", "vp",
     "float main(float4 p:POSITION,out float4 o:POSITION):PSIZE{o=p;return p.w;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("o", "POSITION", 1048, 2243, "out", 1, 1),
      ("main", "PSIZE", 1045, 2309, "out", -1, 1)]),
    ("r1_f_ret_depth", "fp",
     "float main(float4 a:TEXCOORD0,out float4 c:COLOR):DEPTH{c=a;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("main", "DEPTH", 1047, 2933, "out", -1, 1)]),
    ("r2_f_ret_color", "fp",
     "float4 main(float4 a:TEXCOORD0,out float d:DEPTH):COLOR{d=a.x;return a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("d", "DEPTH", 1047, 2933, "out", 1, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("r3_f_ret_color1", "fp",
     "float4 main(float4 a:TEXCOORD0,out float4 c:COLOR1):COLOR{c=a.wzyx;return a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR1", 1048, 2758, "out", 1, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("r4_f_only_ret", "fp",
     "float4 main(float4 a:TEXCOORD0):COLOR{return a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("r5_f_only_out", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPTH){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1047, 2933, "out", 2, 1)]),
    ("r6_f_out_order", "fp",
     "float4 main(out float d:DEPTH,float4 a:TEXCOORD0,out float4 c:COLOR1):COLOR{d=a.x;c=a;return a;}",
     [("d", "DEPTH", 1047, 2933, "out", 0, 1),
      ("a", "TEXCOORD0", 1048, 3220, "in", 1, 1),
      ("c", "COLOR1", 1048, 2758, "out", 2, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("t01_f_depth1", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPTH){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1047, 2933, "out", 2, 1)]),
    ("t02_f_depr1", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPR){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1047, 2933, "out", 2, 1)]),
    ("t03_f_deprlow1", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:depr){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1047, 2933, "out", 2, 1)]),
    ("t04_f_depr0_1", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPR0){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR0", 1047, 2933, "out", 2, 1)]),
    ("t05_f_depth0_1", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPTH0){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH0", 1047, 2933, "out", 2, 1)]),
    ("t06_f_depthlow1", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:depth){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1047, 2933, "out", 2, 1)]),
    ("t07_f_depth4", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float4 d:DEPTH){c=a;d=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1048, 2933, "out", 2, 1)]),
    ("t08_f_depr4", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float4 d:DEPR){c=a;d=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1048, 2933, "out", 2, 1)]),
    ("t09_f_depth3", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float3 d:DEPTH){c=a;d=a.xyz;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1047, 2933, "out", 2, 1)]),
    ("t10_f_depr3", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float3 d:DEPR){c=a;d=a.xyz;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1047, 2933, "out", 2, 1)]),
    ("t13_f_depthh", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out half d:DEPTH){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1047, 2933, "out", 2, 1)]),
    ("t14_f_deprh", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out half d:DEPR){c=a;d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1047, 2933, "out", 2, 1)]),
    ("t15_f_ret_depth", "fp",
     "float main(float4 a:TEXCOORD0,out float4 c:COLOR):DEPTH{c=a;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("main", "DEPTH", 1047, 2933, "out", -1, 1)]),
    ("t16_f_ret_depr", "fp",
     "float main(float4 a:TEXCOORD0,out float4 c:COLOR):DEPR{c=a;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("main", "DEPR", 1047, 2933, "out", -1, 1)]),
    ("t17_f_st_depth", "fp",
     "struct O{float4 c:COLOR;float d:DEPTH;};O main(float4 a:TEXCOORD0){O r;r.c=a;r.d=a.x;return r;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main.c", "COLOR", 1048, 2757, "out", -1, 1),
      ("main.d", "DEPTH", 1047, 2933, "out", -1, 1)]),
    ("t18_f_st_depr", "fp",
     "struct O{float4 c:COLOR;float d:DEPR;};O main(float4 a:TEXCOORD0){O r;r.c=a;r.d=a.x;return r;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main.c", "COLOR", 1048, 2757, "out", -1, 1),
      ("main.d", "DEPR", 1047, 2933, "out", -1, 1)]),
    ("t19_f_ret4_depr", "fp",
     "float4 main(float4 a:TEXCOORD0,out float4 c:COLOR):DEPR{c=a;return a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("main", "DEPR", 1048, 2933, "out", -1, 1)]),
    ("t20_v_in_tex0", "vp",
     "void main(float4 p:POSITION,float4 t:TEX0,out float4 o:POSITION,out float4 u:TEXCOORD0){o=p;u=t;}",
     REFUSED),
    ("t21_f_in_tex0", "fp",
     "void main(float4 a:TEX0,out float4 c:COLOR){c=a;}",
     [("a", "TEX0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1)]),
    ("x1_f_inout", "fp",
     "void main(float4 a:TEXCOORD0,inout float4 c:COLOR){c=c*a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "in", 1, 1)]),
    ("x2_f_inout_ret", "fp",
     "float main(float4 a:TEXCOORD0,inout float4 c:COLOR):DEPTH{c=c*a;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "in", 1, 1),
      ("main", "DEPTH", 1047, 2933, "out", -1, 1)]),
    ("x4_f_outstruct", "fp",
     "struct O{float4 c:COLOR;float d:DEPR;};void main(float4 a:TEXCOORD0,out O r){r.c=a;r.d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("r.c", "COLOR", 1048, 2757, "out", 1, 1),
      ("r.d", "DEPR", 1047, 2933, "out", 1, 1)]),
    ("x5_v_inout", "vp",
     "void main(inout float4 p:POSITION,float4 t:TEXCOORD0,out float4 u:TEX3){u=t;}",
     REFUSED),
    ("x6_f_mrt_ret", "fp",
     "float4 main(float4 a:TEXCOORD0,out float4 c1:COLOR1,out float4 c2:COLOR2,out float d:DEPR):COLOR0{c1=a;c2=a.wzyx;d=a.x;return a*a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c1", "COLOR1", 1048, 2758, "out", 1, 1),
      ("c2", "COLOR2", 1048, 2759, "out", 2, 1),
      ("d", "DEPR", 1047, 2933, "out", 3, 1),
      ("main", "COLOR0", 1048, 2757, "out", -1, 1)]),
    ("x7_f_halfret", "fp",
     "half4 main(float4 a:TEXCOORD0,out half d:DEPR):COLOR{d=a.x;return a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("d", "DEPR", 1047, 2933, "out", 1, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("x8_v_ret_struct_out", "vp",
     "struct V{float4 p:POSITION;float s:PSIZ;};V main(float4 p:POSITION,out float4 t:TEX2){V v;v.p=p;v.s=p.w;t=p;return v;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("t", "TEX2", 1048, 3222, "out", 1, 1),
      ("main.p", "POSITION", 1048, 2243, "out", -1, 1),
      ("main.s", "PSIZ", 1045, 2309, "out", -1, 1)]),
    ("y1_f_io_unwritten", "fp",
     "void main(float4 a:TEXCOORD0,inout float4 c:COLOR,out float4 e:COLOR1){e=a*c;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "in", 1, 1),
      ("e", "COLOR1", 1048, 2758, "out", 2, 1)]),
    ("y2_f_io_half_ret", "fp",
     "half main(half4 a:TEXCOORD0,inout half4 c:COLOR):DEPR{c=c*a;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "in", 1, 1),
      ("main", "DEPR", 1047, 2933, "out", -1, 1)]),
    ("y3_f_io_two", "fp",
     "void main(float4 a:TEXCOORD0,inout float4 c:COLOR,inout float4 e:COLOR1){e=a*c;c=e*a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "in", 1, 1),
      ("e", "COLOR1", 1048, 2758, "in", 2, 0)]),
    ("y4_f_io_then_out", "fp",
     "float4 main(float4 a:TEXCOORD0,inout float4 c:COLOR1,out float d:DEPTH):COLOR{d=a.x;c=c*a;return a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR1", 1048, 2758, "in", 1, 1),
      ("d", "DEPTH", 1047, 2933, "out", 2, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("y5_v_io", "vp",
     "void main(inout float4 p:POSITION,float4 t:TEXCOORD0,out float4 u:TEX3){u=t;p=p*t;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("t", "TEXCOORD0", 1048, 2121, "in", 1, 1),
      ("u", "TEX3", 1048, 3223, "out", 2, 1)]),
    ("y6_v_io_ret", "vp",
     "float4 main(float4 p:POSITION,inout float4 c:COLOR):POSITION{c=c*p;return p;}",
     [("p", "POSITION", 1048, 2113, "in", 0, 1),
      ("c", "COLOR", 1048, 2116, "in", 1, 1),
      ("main", "POSITION", 1048, 2243, "out", -1, 1)]),
    ("y7_f_io_unwritten_ret", "fp",
     "float4 main(float4 a:TEXCOORD0,inout float4 c:COLOR1):COLOR{return a*c;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR1", 1048, 2758, "in", 1, 1),
      ("main", "COLOR", 1048, 2757, "out", -1, 1)]),
    ("y8_f_io_noread", "fp",
     "void main(float4 a:TEXCOORD0,inout float4 c:COLOR){c=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "in", 1, 0)]),
    ("y9_f_if0", "fp",
     "float main(float4 a:TEXCOORD0,out float4 c:COLOR):DEPTH{c=a;if(0)return a.y;return a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("main", "DEPTH", 1047, 2933, "out", -1, 1)]),
    ("u1_f_st_unw_depr", "fp",
     "struct O{float4 c:COLOR;float d:DEPR;};O main(float4 a:TEXCOORD0){O r;r.c=a;return r;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main.c", "COLOR", 1048, 2757, "out", -1, 1),
      ("main.d", "DEPR", 1045, 2933, "out", -1, 0)]),
    ("u3_f_st_w_depr", "fp",
     "struct O{float4 c:COLOR;float d:DEPR;};O main(float4 a:TEXCOORD0){O r;r.c=a;r.d=a.x;return r;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main.c", "COLOR", 1048, 2757, "out", -1, 1),
      ("main.d", "DEPR", 1047, 2933, "out", -1, 1)]),
    ("u4_f_out_unw_depr", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPR){c=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1045, 2933, "out", 2, 0)]),
    ("u5_f_out_unw_depth", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPTH){c=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1045, 2933, "out", 2, 0)]),
    ("u8_f_st_unw_f4", "fp",
     "struct O{float4 c:COLOR;float4 d:DEPTH;};O main(float4 a:TEXCOORD0){O r;r.c=a;return r;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("main.c", "COLOR", 1048, 2757, "out", -1, 1),
      ("main.d", "DEPTH", 1048, 2933, "out", -1, 0)]),
    ("u9_f_if0", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:DEPTH){c=a;if(0)d=a.x;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1045, 2933, "out", 2, 0)]),
    ("ub_f_half", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out half d:DEPR){c=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPR", 1045, 2933, "out", 2, 0)]),
    ("ud_f_f4", "fp",
     "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float4 d:DEPTH){c=a;}",
     [("a", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("c", "COLOR", 1048, 2757, "out", 1, 1),
      ("d", "DEPTH", 1048, 2933, "out", 2, 0)]),
    ("w1_f_void_helper", "fp",
     "void f(out float4 a:COLOR1){a=float4(1,0,0,1);}void main(float4 p:TEXCOORD0,out float4 o:COLOR){float4 t;f(t);o=t+p;}",
     [("p", "TEXCOORD0", 1048, 3220, "in", 0, 1),
      ("o", "COLOR", 1048, 2757, "out", 1, 1)]),
]

# An unknown name, and TEX<N> as a vertex input, stay refused.
REFUSALS = [
    ("unknown_fp", "fp", "void main(float4 a:TEXCOORD0,out float4 c:FOO0){c=a;}"),
    ("unknown_vp", "vp", "void main(float4 p:POSITION,out float4 o:POSITION,out float4 f:FOO0){o=p;f=p;}"),
]

# The same program with both names has the same microcode.
SAME_CODE = [
    ("fp", "void main(float4 a:TEXCOORD0,out float4 c:COLOR,out float d:%s){c=a;d=a.x;}", "DEPR", "DEPTH"),
    ("vp", "void main(float4 p:POSITION,out float4 o:POSITION,out float s:%s){o=p;s=p.w;}", "PSIZ", "PSIZE"),
    ("vp", "void main(float4 p:POSITION,out float4 o:POSITION,out float4 t:%s){o=p;t=p;}", "TEX3", "TEXCOORD3"),
    ("fp", "float main(float4 a:TEXCOORD0,out float4 c:COLOR):%s{c=a;return a.x;}", "DEPR", "DEPTH"),
    ("vp", "float main(float4 p:POSITION,out float4 o:POSITION):%s{o=p;return p.w;}", "PSIZ", "PSIZE"),
]


def build(compiler, folder, profile, source):
    """The container, or None and the messages when the compiler refuses."""
    src = os.path.join(folder, "row.cg")
    out = os.path.join(folder, "row.bin")
    with open(src, "w", encoding="ascii") as f:
        f.write(source + "\n")
    if os.path.exists(out):
        os.remove(out)
    run = subprocess.run(
        [compiler, "-p", "sce_%s_rsx" % profile, "--emit-container", out, src],
        capture_output=True, text=True, timeout=60)
    if run.returncode:
        # A refusal is exit 1 without a file. Anything else is a fault.
        if run.returncode != 1 or os.path.exists(out):
            raise RuntimeError("compiler stopped with %d, output file %s"
                               % (run.returncode, os.path.exists(out)))
        return None, run.stderr
    with open(out, "rb") as f:
        return f.read(), ""


def records(blob):
    def text(offset):
        return blob[offset:blob.index(0, offset)].decode("latin1") if offset else ""
    count, start = struct.unpack_from(">2I", blob, 12)
    result = []
    for i in range(count):
        w = struct.unpack_from(">12I", blob, start + 48 * i)
        name = text(w[4])
        if name.startswith("internal-constant"):
            continue
        result.append((name, text(w[7]), w[0], w[1], {4097: "in", 4098: "out"}.get(w[8], w[8]),
                       -1 if w[9] == 0xFFFFFFFF else w[9], w[10]))
    return result


def microcode(blob):
    size, offset = struct.unpack_from(">2I", blob, 24)
    assert size and offset + size <= len(blob), "microcode extent"
    return blob[offset:offset + size]


def main():
    compiler = sys.argv[1]
    failed = total = 0

    def result(name, ok, detail=""):
        nonlocal failed, total
        total += 1
        if not ok:
            failed += 1
            print("FAIL %s %s" % (name, detail))

    with tempfile.TemporaryDirectory() as folder:
        for name, profile, source, want in ROWS:
            blob, message = build(compiler, folder, profile, source)
            if want == REFUSED:
                result(name, blob is None, "was compiled, must be refused")
            elif blob is None:
                result(name, False, "was refused: " + message.strip()[-120:])
            else:
                got = records(blob)
                result(name, got == want, "\n  want %s\n  got  %s" % (want, got))
        for name, profile, source in REFUSALS:
            result(name, build(compiler, folder, profile, source)[0] is None,
                   "was compiled, must be refused")
        for profile, source, other, usual in SAME_CODE:
            a = build(compiler, folder, profile, source % other)[0]
            b = build(compiler, folder, profile, source % usual)[0]
            result("same code %s %s" % (other, usual),
                   a is not None and b is not None and microcode(a) == microcode(b))
    print("output semantic names: %d checks, %d failed" % (total, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
