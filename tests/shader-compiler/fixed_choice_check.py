"""Known numbers that are chosen at run time are limited to 2 in a fixed.

fixed y = c ? 3.0 : 5.0 is 2 on the established compiler, also with 3.0f, whole
numbers and nested choices, however the value gets into the fixed: a declaration,
an assignment, a cast, a constructor, an argument, a result or a component.  The
numbers are not rounded, and with one run-time value among them all stay.  A half
is not limited.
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
    ('init_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3.0:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?3.0:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?3.0:5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?3.0:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_ff', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3.0:5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_ff', '$ G(int i,int j,int r,float f){const int c=0;return (i?3.0:5.0);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('el_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z=a.xy;z.y=(i?3.0:5.0);float y=z.y;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?3.0:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctv_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$2((i?3.0:5.0),a.x).x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('brc_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z={(i?3.0:5.0),a.x};float y=z.x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_fi', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_fi', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3:5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?3:5));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_ii', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3:5));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_ii', '$ G(int i,int j,int r,float f){const int c=0;return (i?3:5);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('el_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z=a.xy;z.y=(i?3:5);float y=z.y;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctv_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$2((i?3:5),a.x).x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('brc_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z={(i?3:5),a.x};float y=z.x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?3.0f:5.0f));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_fs', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3.0f:5.0f));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_fs', '$ G(int i,int j,int r,float f){const int c=0;return (i?3.0f:5.0f);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('el_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z=a.xy;z.y=(i?3.0f:5.0f);float y=z.y;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctv_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$2((i?3.0f:5.0f),a.x).x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('brc_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z={(i?3.0f:5.0f),a.x};float y=z.x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_f1', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?.1:.3);return float4(y,y*1f,0,1);', [0.3, 0.3, 0.0, 1.0], [0.3, 0.3, 0.0, 1.0], [0.3, 0.3, 0.0, 1.0], None),
    ('arg_f1', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?.1:.3));return float4(y,y*1f,0,1);', [0.3, 0.3, 0.0, 1.0], [0.3, 0.3, 0.0, 1.0], [0.3, 0.3, 0.0, 1.0], None),
    ('init_f2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?3.0:.3);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], None),
    ('arg_f2', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?3.0:.3));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], None),
    ('init_rr', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3.0:r);return float4(y,y*1f,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], None),
    ('arg_rr', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3.0:r));return float4(y,y*1f,0,1);', [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0], None),
    ('init_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?3.0:r);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('asg_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(j?3.0:r);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ctor_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((j?3.0:r));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('cast_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(j?3.0:r);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('arg_r2', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?3.0:r));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ret_r2', '$ G(int i,int j,int r,float f){const int c=0;return (j?3.0:r);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('el_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z=a.xy;z.y=(j?3.0:r);float y=z.y;return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('cst_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(j?3.0:r);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ctv_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$2((j?3.0:r),a.x).x;return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('brc_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z={(j?3.0:r),a.x};float y=z.x;return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('init_fv', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3.0:f);return float4(y,y*1f,0,1);', [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], None),
    ('arg_fv', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3.0:f));return float4(y,y*1f,0,1);', [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], None),
    ('init_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('asg_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ctor_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((j?3.0:f));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('cast_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('arg_f3', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?3.0:f));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ret_f3', '$ G(int i,int j,int r,float f){const int c=0;return (j?3.0:f);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('el_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z=a.xy;z.y=(j?3.0:f);float y=z.y;return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('cst_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ctv_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$2((j?3.0:f),a.x).x;return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('brc_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z={(j?3.0:f),a.x};float y=z.x;return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('init_f4', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?3.0f:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('arg_f4', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?3.0f:f));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('init_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?(j?3:4):5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_W', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?(j?3:4):5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_W', '$ G(int i,int j,int r,float f){const int c=0;return (i?(j?3:4):5.0);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('el_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z=a.xy;z.y=(i?(j?3:4):5.0);float y=z.y;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctv_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$2((i?(j?3:4):5.0),a.x).x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('brc_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 z={(i?(j?3:4):5.0),a.x};float y=z.x;return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_D', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?(j?3.0:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_D', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?(j?3.0:4):5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_DR', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?(j?3.0:r):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], None),
    ('arg_DR', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?(j?3.0:r):5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], None),
    ('init_neg', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?-3.0:-5.0);return float4(y,y*1f,0,1);', [-5.0, -5.0, 0.0, 1.0], [-5.0, -5.0, 0.0, 1.0], [-2.0, -2.0, 0.0, 1.0], [-2.0, -2.0, 0.0, 1.0]),
    ('arg_neg', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?-3.0:-5.0));return float4(y,y*1f,0,1);', [-5.0, -5.0, 0.0, 1.0], [-5.0, -5.0, 0.0, 1.0], [-2.0, -2.0, 0.0, 1.0], [-2.0, -2.0, 0.0, 1.0]),
    ('init_known', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(c?3.0:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0]),
    ('arg_known', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((c?3.0:5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0], [1.999023, 1.999023, 0.0, 1.0]),
    ('init_sgl', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?2049.0:1.0);return float4(y,y*1f,0,1);', [2049.0, 2049.0, 0.0, 1.0], [2049.0, 2049.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], None),
    ('arg_sgl', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?2049.0:1.0));return float4(y,y*1f,0,1);', [2049.0, 2049.0, 0.0, 1.0], [2049.0, 2049.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], None),
    ('init_sum', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=((i?3.0:5.0)+(j?1.0:2.0));return float4(y,y*1f,0,1);', [6.0, 6.0, 0.0, 1.0], [6.0, 6.0, 0.0, 1.0], [6.0, 6.0, 0.0, 1.0], None),
    ('arg_sum', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F(((i?3.0:5.0)+(j?1.0:2.0)));return float4(y,y*1f,0,1);', [6.0, 6.0, 0.0, 1.0], [6.0, 6.0, 0.0, 1.0], [6.0, 6.0, 0.0, 1.0], None),
    ('v2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 y=i?float2(3,4):float2(5,.1);return float4(y,y*1f);', [5.0, 0.1, 5.0, 0.1], [5.0, 0.1, 5.0, 0.1], [2.0, 0.1, 2.0, 0.1], None),
    ('v2n', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 y=i?float2(3,4):5.0;return float4(y,y*1f);', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('v2i', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 y=i?int2(3,4):int2(5,6);return float4(y,y*1f);', [5.0, 6.0, 5.0, 6.0], [5.0, 6.0, 5.0, 6.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('v2r', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 y=j?float2(3,.1):a.xy;return float4(y,y*1f);', [3.0, 0.1, 3.0, 0.1], [3.0, 0.1, 3.0, 0.1], [3.0, 0.1, 3.0, 0.1], None),
    ('spl', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 y=(i?3.0:5.0);return float4(y,y*1f);', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('v2c', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$2 y=$2(i?float2(3,4):float2(5,.1));return float4(y,y*1f);', [5.0, 0.1, 5.0, 0.1], None, [2.0, 0.1, 2.0, 0.1], None),
]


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
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("fixed-choice: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
