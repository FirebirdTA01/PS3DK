"""One number beside a vector in a ?: whose condition is known.

float2 w = true ? v.x : v.xy; repeats v.x.  The choice was replaced by the bare
number: float4(w, 0, 1) was refused, and length(w) was |v.x|.
"""
import math
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

A = [1.0, 0.5, 0.25, 1.5]
# name, file scope, body ($ is half or fixed); the lanes measured for half in a
# vertex and a fragment program, then for fixed.  None: not evaluated there.
CASES = [
    ('lr_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lr_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w.x,w.y,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lr_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w.yx,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lr_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w*a.zw,0,1);', [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], None),
    ('lr_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(w.y,0,0,1);', [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0]),
    ('lr_l', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.x:a.xy;return float4(length(w),0,0,1);', [1.414214, 0.0, 0.0, 1.0], None, [1.414214, 0.0, 0.0, 1.0], None),
    ('ln_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0]),
    ('ln_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w.x,w.y,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0]),
    ('ln_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w*a.zw,0,1);', [0.75, 4.5, 0.0, 1.0], [0.75, 4.5, 0.0, 1.0], [0.4997559, 2.998535, 0.0, 1.0], [0.4997559, 2.998535, 0.0, 1.0]),
    ('ln_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?3.0:a.xy;return float4(w.y,0,0,1);', [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], [1.999023, 0.0, 0.0, 1.0], [1.999023, 0.0, 0.0, 1.0]),
    ('ls_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ls_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w.x,w.y,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ls_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w.yx,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ls_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w*a.zw,0,1);', [1.25, 7.5, 0.0, 1.0], [1.25, 7.5, 0.0, 1.0], [0.5, 3.0, 0.0, 1.0], [0.5, 3.0, 0.0, 1.0]),
    ('ls_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(w.y,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ls_l', '', 'int i=(int)a.y;float c=1.0;$2 w=true?(i?3.0:5.0):a.xy;return float4(length(w),0,0,1);', [7.071067, 0.0, 0.0, 1.0], None, [2.828427, 0.0, 0.0, 1.0], None),
    ('lc_w', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lc_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w.x,w.y,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lc_m', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w*a.zw,0,1);', [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], None),
    ('lc_y', '', 'int i=(int)a.y;float c=1.0;$2 w=(c==1.0)?a.x:a.xy;return float4(w.y,0,0,1);', [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0]),
    ('lf_w', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lf_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w.x,w.y,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lf_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w.yx,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
    ('lf_m', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w*a.zw,0,1);', [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], [0.25, 1.5, 0.0, 1.0], None),
    ('lf_y', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(w.y,0,0,1);', [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 1.0]),
    ('lf_l', '', 'int i=(int)a.y;float c=1.0;$2 w=false?a.xy:a.x;return float4(length(w),0,0,1);', [1.414214, 0.0, 0.0, 1.0], None, [1.414214, 0.0, 0.0, 1.0], None),
    ('li_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], None),
    ('li_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w.x,w.y,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], None),
    ('li_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w*a.zw,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], None),
    ('li_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?i:int2(1,2);return float4(w.y,0,0,1);', [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0]),
    ('la_w', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('la_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w.x,w.y,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('la_m', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w*a.zw,0,1);', [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], None),
    ('la_y', '', 'int i=(int)a.y;float c=1.0;$2 w=true?a.w:float2(1.0,2.0);return float4(w.y,0,0,1);', [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0]),
    ('lb_w', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('lb_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w.x,w.y,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('lb_m', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w*a.zw,0,1);', [0.75, 4.5, 0.0, 1.0], [0.75, 4.5, 0.0, 1.0], [0.75, 4.5, 0.0, 1.0], None),
    ('lb_y', '', 'int i=(int)a.y;float c=1.0;$2 w=c>0.0?a.w*2:a.xy;return float4(w.y,0,0,1);', [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], None),
    ('lrt_w', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('lrt_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w.x,w.y,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0]),
    ('lrt_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w.yx,0,1);', [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], [1.5, 1.5, 0.0, 1.0], None),
    ('lrt_m', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w*a.zw,0,1);', [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], [0.375, 2.25, 0.0, 1.0], None),
    ('lrt_y', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(w.y,0,0,1);', [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], [1.5, 0.0, 0.0, 1.0], None),
    ('lrt_l', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.xy:a.w;return float4(length(w),0,0,1);', [2.12132, 0.0, 0.0, 1.0], None, [2.12132, 0.0, 0.0, 1.0], None),
    ('lrt2_w', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w,0,1);', [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0]),
    ('lrt2_xy', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w.x,w.y,0,1);', [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0], [1.0, 0.5, 0.0, 1.0]),
    ('lrt2_yx', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w.yx,0,1);', [0.5, 1.0, 0.0, 1.0], [0.5, 1.0, 0.0, 1.0], [0.5, 1.0, 0.0, 1.0], None),
    ('lrt2_m', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w*a.zw,0,1);', [0.25, 0.75, 0.0, 1.0], [0.25, 0.75, 0.0, 1.0], [0.25, 0.75, 0.0, 1.0], None),
    ('lrt2_y', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(w.y,0,0,1);', [0.5, 0.0, 0.0, 1.0], [0.5, 0.0, 0.0, 1.0], [0.5, 0.0, 0.0, 1.0], None),
    ('lrt2_l', '', 'int i=(int)a.y;float c=1.0;$2 w=i?a.w:a.xy;return float4(length(w),0,0,1);', [1.118034, 0.0, 0.0, 1.0], None, [1.118034, 0.0, 0.0, 1.0], None),
    ('l4a', '', '$4 w=false?a:a.x;return w;', [1.0, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0], [1.0, 1.0, 1.0, 1.0]),
    ('l4b', '', '$4 w=true?a.y:a;return w.wzyx;', [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5]),
    ('l4c', '', 'return true?a.y:a;', [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5], [0.5, 0.5, 0.5, 0.5]),
    ('l3', '', '$3 w=true?a.y:a.xyz;return float4(w,1);', [0.5, 0.5, 0.5, 1.0], [0.5, 0.5, 0.5, 1.0], [0.5, 0.5, 0.5, 1.0], [0.5, 0.5, 0.5, 1.0]),
    ('ld', '', 'return float4((true?a.y:a.xy),0,1);', [0.5, 0.5, 0.0, 1.0], [0.5, 0.5, 0.0, 1.0], [0.5, 0.5, 0.0, 1.0], [0.5, 0.5, 0.0, 1.0]),
    ('ldd', '', 'return float4((true?a.y:a.xy)*2,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]),
]
# type, file scope, parameters, choice, the same value written out: the containers
# are equal, for numbers that are parameters or file-scope variables as well.
PAIRS = [
    ('float', '', 'float x:TEXCOORD1,float2 v:TEXCOORD2', 'true?x:v', 'float2(x,x)'),
    ('float', '', 'float x:TEXCOORD1,float2 v:TEXCOORD2', 'false?v:x', 'float2(x,x)'),
    ('float', '', 'uniform float x,float2 v:TEXCOORD2', 'true?x:v', 'float2(x,x)'),
    ('float', '', 'uniform float x,float2 v:TEXCOORD2', 'false?v:x', 'float2(x,x)'),
    ('float', '', 'uniform float x,uniform float2 v', 'true?x:v', 'float2(x,x)'),
    ('float', '', 'uniform float x,uniform float2 v', 'false?v:x', 'float2(x,x)'),
    ('float', 'uniform float x;uniform float2 v;', '', 'true?x:v', 'float2(x,x)'),
    ('float', 'uniform float x;uniform float2 v;', '', 'false?v:x', 'float2(x,x)'),
    ('float', 'float x;float2 v;', '', 'true?x:v', 'float2(x,x)'),
    ('float', 'float x;float2 v;', '', 'false?v:x', 'float2(x,x)'),
    ('float', 'struct S{float x:TEXCOORD1;float2 v:TEXCOORD2;};', 'S s', 'true?s.x:s.v', 'float2(s.x,s.x)'),
    ('float', 'struct S{float x:TEXCOORD1;float2 v:TEXCOORD2;};', 'S s', 'false?s.v:s.x', 'float2(s.x,s.x)'),
    ('float', 'struct S{float x;float2 v;};uniform S s;', '', 'true?s.x:s.v', 'float2(s.x,s.x)'),
    ('float', 'struct S{float x;float2 v;};uniform S s;', '', 'false?s.v:s.x', 'float2(s.x,s.x)'),
    ('float', 'struct S{float x;float2 v;};', 'uniform S s', 'true?s.x:s.v', 'float2(s.x,s.x)'),
    ('float', 'struct S{float x;float2 v;};', 'uniform S s', 'false?s.v:s.x', 'float2(s.x,s.x)'),
    ('float', 'uniform float x[2];uniform float2 v;', '', 'true?x[1]:v', 'float2(x[1],x[1])'),
    ('float', 'uniform float x[2];uniform float2 v;', '', 'false?v:x[1]', 'float2(x[1],x[1])'),
    ('half', '', 'half x:TEXCOORD1,half2 v:TEXCOORD2', 'true?x:v', 'half2(x,x)'),
    ('half', '', 'half x:TEXCOORD1,half2 v:TEXCOORD2', 'false?v:x', 'half2(x,x)'),
    ('int', '', 'uniform int x,uniform int2 v', 'true?x:v', 'int2(x,x)'),
    ('int', '', 'uniform int x,uniform int2 v', 'false?v:x', 'int2(x,x)'),
    ('bool', '', 'uniform bool x,uniform bool2 v', 'true?x:v', 'bool2(x,x)'),
    ('bool', '', 'uniform bool x,uniform bool2 v', 'false?v:x', 'bool2(x,x)'),
    ('float', 'float2 f(float x,float2 v){return true?x:v;}', 'float x:TEXCOORD1,float2 v:TEXCOORD2', 'f(x,v)', 'float2(x,x)'),
    ('float', 'uniform float2x2 m;', '', 'true?m[0][1]:m[1]', 'float2(m[0][1],m[0][1])'),
    ('float', 'uniform float2x2 m;', '', 'false?m[1]:m[0][1]', 'float2(m[0][1],m[0][1])'),
    ('float', '', 'uniform float x=2.0,uniform float2 v=float2(4.0,5.0)', 'true?x:v', 'float2(x,x)'),
    ('float', '', 'uniform float x=2.0,uniform float2 v=float2(4.0,5.0)', 'false?v:x', 'float2(x,x)'),
    ('float', '', 'float x:TEXCOORD1,float2 v:TEXCOORD2,uniform bool b', '(false&&b)?v:x', 'float2(x,x)'),
    ('float', '', 'float x:TEXCOORD1,float2 v:TEXCOORD2,uniform bool b', '(true||b)?x:v', 'float2(x,x)'),
    ('float', '', 'float x:TEXCOORD1,float2 v:TEXCOORD2', 'true?(false?v:x):v', 'float2(x,x)'),
    ('float', '', 'float x:TEXCOORD1,float2 v:TEXCOORD2', 'true?(true?x:v):v', 'float2(x,x)'),
]
USES = ["float4(w,0,1)", "float4(dot(w,w),0,0,1)", "float4(w.y,0,0,1)", "float4(w*w,w)"]


def pair_problem(item):
    compiler, stage, (kind, scope, parameters, *forms), use = item
    blobs = []
    for form in forms:
        with tempfile.TemporaryDirectory() as directory:
            src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
            src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0%s):%s{%s2 w=%s;return %s;}\n" % (
                scope, "," + parameters if parameters else "", "COLOR" if stage == "fp" else "POSITION", kind, form, use),
                encoding="utf-8")
            run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            if run.returncode or not output.exists():
                return "%s %s %s: refused" % (stage, form, use)
            blobs.append(output.read_bytes())
    return None if blobs[0] == blobs[1] else "%s %s %s: not like %s" % (stage, *forms[:1], use, forms[1])


def evaluate(compiler, stage, scope, body):
    source = "%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s}\n" % (scope, "COLOR" if stage == "fp" else "POSITION", body)
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(source, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        if run.returncode or not output.exists():
            return "refused: " + (run.stdout + run.stderr).strip()[-200:]
        blob = output.read_bytes()
    try:
        return list(fp_eval.evaluate(blob, {"TEX0": A}) if stage == "fp" else vp.evaluate(
            blob, {}, inputs={8: A}, binary32=True, predication=True, indexed_constants=True)[0])
    except (AssertionError, fp_eval.Unmodelled) as problem:
        return "not evaluated: %r" % problem


def near(got, want):
    return not isinstance(got, str) and len(got) == len(want) and all(
        math.isclose(g, w, rel_tol=5e-7, abs_tol=1e-9) for g, w in zip(got, want))


def main():
    compiler = sys.argv[1]
    assert not near([0.1], [0.09997559]) and not near([math.nan], [0.1]) and near([0.0999755859375], [0.09997559])
    jobs = [(stage, kind, name, scope.replace("$", kind), body.replace("$", kind), want)
            for name, scope, body, *values in CASES
            for (kind, stage), want in zip((("half", "vp"), ("half", "fp"), ("fixed", "vp"), ("fixed", "fp")), values)
            if want is not None]
    with ThreadPoolExecutor(2) as pool:
        got = list(pool.map(lambda job: evaluate(compiler, job[0], job[3], job[4]), jobs))
    failures = ["%s %s %s: %s, expected %s" % (*job[:3], g, job[5]) for job, g in zip(jobs, got) if not near(g, job[5])]
    pairs = [(compiler, stage, pair, use) for pair in PAIRS for use in USES for stage in ("vp", "fp")]
    with ThreadPoolExecutor(2) as pool:
        failures += [problem for problem in pool.map(pair_problem, pairs) if problem]
    jobs += pairs
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("known-condition-width: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
