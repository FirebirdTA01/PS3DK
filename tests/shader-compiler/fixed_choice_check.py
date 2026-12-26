"""Known numbers that are chosen at run time are limited to 2 in a fixed.

fixed y = c ? 3.0 : 5.0 is 2 on the established compiler, also with 3.0f, whole
numbers and nested choices, whether by a declaration, an assignment, a cast, an
argument or a result.  The numbers are not rounded, and with one run-time value
among them all stay.  So does a number that a named variable was given before,
float v = c ? 3.0 : 5.0; fixed y = v;, and one component of a vector.  A half is
not limited.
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
    ('cst_ff', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?3.0:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_fi', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3:5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_fi', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3:5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?3:5));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_ii', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3:5));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_ii', '$ G(int i,int j,int r,float f){const int c=0;return (i?3:5);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_ii', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?3:5);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('init_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?3.0f:5.0f));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_fs', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3.0f:5.0f));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_fs', '$ G(int i,int j,int r,float f){const int c=0;return (i?3.0f:5.0f);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_fs', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?3.0f:5.0f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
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
    ('cst_r2', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(j?3.0:r);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('init_fv', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?3.0:f);return float4(y,y*1f,0,1);', [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], None),
    ('arg_fv', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?3.0:f));return float4(y,y*1f,0,1);', [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], [4.5, 4.5, 0.0, 1.0], None),
    ('init_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('asg_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ctor_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((j?3.0:f));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('cast_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('arg_f3', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?3.0:f));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('ret_f3', '$ G(int i,int j,int r,float f){const int c=0;return (j?3.0:f);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('cst_f3', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(j?3.0:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('init_f4', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(j?3.0f:f);return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('arg_f4', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((j?3.0f:f));return float4(y,y*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('init_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('asg_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;$ y=a.x;y=(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ctor_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=$((i?(j?3:4):5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cast_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=($)(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('arg_W', 'float F($ v){return v;} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=F((i?(j?3:4):5.0));return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ret_W', '$ G(int i,int j,int r,float f){const int c=0;return (i?(j?3:4):5.0);} ', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;float y=G(i,j,r,f);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('cst_W', '', 'int i=(int)a.y,j=(int)a.w,r=(int)a.w;float f=a.w*3;const int c=0;const $ y=(i?(j?3:4):5.0);return float4(y,y*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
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
    # Through names, calls and casts; other widths; values used twice; parts of a
    # vector, which keep their number when the whole vector is used.
    ('fa_inl', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?3.0:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_par', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=((i?3.0:5.0));return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_fl', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=(float)(i?3.0:5.0);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_flc', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=float(i?3.0:5.0);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_in', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=(int)(i?3.0:5.0);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fa_call', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=F(i);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_callv', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=K(i);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fa_q', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=Q(i?3.0:5.0);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fa_nest', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?(j?3.0:4.0):5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_kn', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=true?(i?3.0:5.0):a.x;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_kn2', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?(true?3.0:a.x):5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_negl', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?-3.0:-5.0;return float4(x,x*1f,0,1);', [-5.0, -5.0, 0.0, 1.0], [-5.0, -5.0, 0.0, 1.0], [-2.0, -2.0, 0.0, 1.0], [-2.0, -2.0, 0.0, 1.0]),
    ('fa_arith', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?1.0+2.0:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_comma', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=(j,i?3.0:5.0);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_ctorn', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?float2(3.0,a.x).x:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_fin', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?F(1):5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fa_calll', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=i?Q(3.0):5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_v', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v=i?3.0:5.0;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fb_vh', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;half v=i?3.0:5.0;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], None),
    ('fb_vi', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;int v=i?3:5;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fb_cv', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const float v=i?3.0:5.0;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fb_asg', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v;v=i?3.0:5.0;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fb_if', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v=4;if(i)v=3;else v=5;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], None, [5.0, 5.0, 0.0, 1.0], None),
    ('fb_loop', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v=4;for(int k=0;k<2;k++)v=i?v:5.0;$ x=v;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fb_leaf', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v=3;$ x=i?v:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafc', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const float v=3;$ x=i?v:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafcc', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const float v=3,w=5;$ x=i?v:w;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafs', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;static const float v=3;$ x=i?v:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafi', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const int v=3;$ x=i?v:5;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leaff', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v=3,w=5;$ x=i?v:w;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafe', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const float v=3;$ x=i?v+1:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafx', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const float2 v=float2(3,4);$ x=i?v.x:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafy', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float2 v=float2(3,4);$ x=i?v.x:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_leafa', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;float v[2]={3,4};$ x=i?v[0]:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_fx', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;fixed y=i?3.0:5.0;$ x=y;return float4(x,x*1f,0,1);', [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_arg', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=P(i?3.0:5.0);return float4(x,x*1f,0,1);', [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_vecl', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$2 y=i?float2(3,4):float2(5,6);$ x=y.x;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_cond', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;const int c=1;$ x=c?(i?3.0:5.0):a.x;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_cond2', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;int c=1;$ x=c?(i?3.0:5.0):a.x;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fb_pl', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=a.x;x+=i?3.0:5.0;return float4(x,x*1f,0,1);', [6.0, 6.0, 0.0, 1.0], None, [3.0, 3.0, 0.0, 1.0], None),
    ('fb_mlt', 'float F(int i){return i?3.0:5.0;} float K(int i){float v=i?3.0:5.0;return v;} fixed P(fixed v){return v;} float Q(float v){return v;} ', 'int i=(int)a.y,j=(int)a.x;$ x=a.x;x*=i?3.0:5.0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], None, [2.0, 2.0, 0.0, 1.0], None),
    ('fc_ret', 'fixed F(int i){return i?3.0:5.0;}', 'int i=(int)a.y;$ x=F(i);return float4(x,x*1f,0,1);', [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fd_lf', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;$ x=i?5.0:F(j);return float4(x,x*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fd_lrun', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;float v=a.w*2;$ x=i?5.0:v;return float4(x,x*1f,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], None),
    ('fd_lfix', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;fixed v=j?3.0:4.0;$ x=i?5.0:v;return float4(x,x*1f,0,1);', [2.0, 2.0, 0.0, 1.0], None, [2.0, 2.0, 0.0, 1.0], None),
    ('fd_early', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;$ x=E(i,a.w);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], None, [5.0, 5.0, 0.0, 1.0], None),
    ('fd_two', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;float v=i?3.0:5.0;$ x=v;$ z=i?3.0:5.0;x=x+z*0;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fd_reuse', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;$ x=i?3.0:5.0;float q=i?3.0:5.0;x=q;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fd_asgx', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;float q;$ x=q=(i?3.0:5.0);return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fd_arr', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;$ z[2];z[0]=i?3.0:5.0;z[1]=0;$ x=z[0];return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fd_arrv', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;float v=i?3.0:5.0;$ z[2]={v,0};$ x=z[0];return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fd_ctv', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;float v=i?3.0:5.0;$ x=$2(v,0).x;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('fd_st', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;S z={i?3.0:5.0};$ x=z.m;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('fd_stv', 'float K(int i){float v=i?3.0:5.0;return v;} float F(int i){return i?3.0:5.0;} float E(int i,float r){if(i>5)return r;return i?3.0:5.0;} struct S{$ m;}; ', 'int i=(int)a.y,j=(int)a.x;float v=i?3.0:5.0;S z={v};$ x=z.m;return float4(x,x*1f,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0]),
    ('ha_d2', '', 'int i=(int)a.y;$2 w=(i?3.0:5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_c2', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0));return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_k2', '', 'int i=(int)a.y;$2 w=($2)(i?3.0:5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_a2', '', 'int i=(int)a.y;$2 w=a.x;w=(i?3.0:5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_d3', '', 'int i=(int)a.y;$3 w=(i?3.0:5.0);return float4(w,1);', [5.0, 5.0, 5.0, 1.0], [5.0, 5.0, 5.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('ha_c3', '', 'int i=(int)a.y;$3 w=$3((i?3.0:5.0));return float4(w,1);', [5.0, 5.0, 5.0, 1.0], [5.0, 5.0, 5.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('ha_k3', '', 'int i=(int)a.y;$3 w=($3)(i?3.0:5.0);return float4(w,1);', [5.0, 5.0, 5.0, 1.0], [5.0, 5.0, 5.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('ha_a3', '', 'int i=(int)a.y;$3 w=a.x;w=(i?3.0:5.0);return float4(w,1);', [5.0, 5.0, 5.0, 1.0], [5.0, 5.0, 5.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('ha_d4', '', 'int i=(int)a.y;$4 w=(i?3.0:5.0);return w;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ha_c4', '', 'int i=(int)a.y;$4 w=$4((i?3.0:5.0));return w;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ha_k4', '', 'int i=(int)a.y;$4 w=($4)(i?3.0:5.0);return w;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ha_a4', '', 'int i=(int)a.y;$4 w=a.x;w=(i?3.0:5.0);return w;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ha_di2', '', 'int i=(int)a.y;$2 w=i?3:5;return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_v2', '', 'int i=(int)a.y;$2 w=(i?float2(3.0,4.0):float2(5.0,6.0));return float4(w,0,1);', [5.0, 6.0, 0.0, 1.0], [5.0, 6.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_mx', '', 'int i=(int)a.y;$2 w=i?3.0:float2(5.0,6.0);return float4(w,0,1);', [5.0, 6.0, 0.0, 1.0], [5.0, 6.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ha_mxr', '', 'int i=(int)a.y;$2 w=i?a.w*2:5.0;return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], None),
    ('ia_s1', '', 'int i=(int)a.y,j=(int)a.x;float v=i?3.0:5.0;float f=v;$ w=i?v:f;return float4(v,w,f,i);', [5.0, 5.0, 5.0, 0.0], [5.0, 5.0, 5.0, 0.0], [5.0, 5.0, 5.0, 0.0], [5.0, 5.0, 5.0, 0.0]),
    ('ia_s2', '', 'int i=(int)a.y,j=(int)a.x;float v=j?3.0:4.0;$ w=i?5.0:v;return float4(w,v,w,1);', [3.0, 3.0, 3.0, 1.0], [3.0, 3.0, 3.0, 1.0], [3.0, 3.0, 3.0, 1.0], None),
    ('ia_s3', '', 'int i=(int)a.y,j=(int)a.x;float v=3;$ w=i?v:5.0;return float4(w,v,w,1);', [5.0, 3.0, 5.0, 1.0], [5.0, 3.0, 5.0, 1.0], [2.0, 3.0, 2.0, 1.0], [2.0, 3.0, 2.0, 1.0]),
    ('ia_s4', '', 'int i=(int)a.y,j=(int)a.x;const float v=3;$ w=i?v:5.0;return float4(w,v,w,1);', [5.0, 3.0, 5.0, 1.0], [5.0, 3.0, 5.0, 1.0], [2.0, 3.0, 2.0, 1.0], [2.0, 3.0, 2.0, 1.0]),
    ('ia_s5', '', 'int i=(int)a.y,j=(int)a.x;float v=3;v=v+1;$ w=i?v:5.0;return float4(v,w,v,1);', [4.0, 5.0, 4.0, 1.0], [4.0, 5.0, 4.0, 1.0], [4.0, 2.0, 4.0, 1.0], [4.0, 2.0, 4.0, 1.0]),
    ('ia_s6', '', 'int i=(int)a.y,j=(int)a.x;$ w=i?3.0:5.0;return float4(w,w,w,1);', [5.0, 5.0, 5.0, 1.0], [5.0, 5.0, 5.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('ia_s7', '', 'int i=(int)a.y,j=(int)a.x;$ w=i?3.0:5.0;$ u=i?3.0:5.0;return float4(w,u,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ia_s8', '', 'int i=(int)a.y,j=(int)a.x;$ w=i?3.0:5.0;float u=i?3.0:5.0;return float4(w,u,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 5.0, 0.0, 1.0], [2.0, 5.0, 0.0, 1.0]),
    ('ia_s9', '', 'int i=(int)a.y,j=(int)a.x;$ w=i?(j?3.0:4.0):5.0;float u=j?3.0:4.0;return float4(w,u,0,1);', [5.0, 3.0, 0.0, 1.0], [5.0, 3.0, 0.0, 1.0], [2.0, 3.0, 0.0, 1.0], [2.0, 3.0, 0.0, 1.0]),
    ('ia_s10', '', 'int i=(int)a.y,j=(int)a.x;float2 v=float2(3,4);$ w=i?v.x:5.0;return float4(w,v,1);', [5.0, 3.0, 4.0, 1.0], [5.0, 3.0, 4.0, 1.0], [2.0, 3.0, 4.0, 1.0], [2.0, 3.0, 4.0, 1.0]),
    ('ia_s11', '', 'int i=(int)a.y,j=(int)a.x;$ w=i?3.0:5.0;return float4(w*a.x,w+a.x,w,1);', [5.0, 6.0, 5.0, 1.0], [5.0, 6.0, 5.0, 1.0], [2.0, 3.0, 2.0, 1.0], [2.0, 3.0, 2.0, 1.0]),
    ('ja_ueq', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$2 w=u.y==1.0?(i?3.0:5.0):a.xy;return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ja_ueqv', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$2 w=u.y==1.0?(i?3.0:5.0):float2(4.0,5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ja_ueq3', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$3 w=u.y==1.0?(i?3.0:5.0):a.xyz;return float4(w,1);', [5.0, 5.0, 5.0, 1.0], [5.0, 5.0, 5.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('ja_ueq4', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$4 w=u.y==1.0?(i?3.0:5.0):a;return w;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ja_t4', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$4 w=true?(i?3.0:5.0):a;return w;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ja_f', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$2 w=u.y==0.0?a.xy:(i?3.0:5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ja_n1', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$2 w=i?a.x>9.0?float2(1.0,1.0):float2(4.0,3.0):(i?3.0:5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], None),
    ('ja_n2', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$2 w=i?float2(5.0,6.0):(j?3.0:4.0);return float4(w,0,1);', [3.0, 3.0, 0.0, 1.0], [3.0, 3.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ja_n7', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$2 w=i?3.0:float2(5.0,6.0);return float4(w,0,1);', [5.0, 6.0, 0.0, 1.0], [5.0, 6.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ja_n8', '', 'int i=(int)a.y,j=(int)a.x;float2 u=a.xy;u.y=1.0;$3 w=i?float3(5.0,6.0,7.0):(j?3:4);return float4(w,1);', [3.0, 3.0, 3.0, 1.0], [3.0, 3.0, 3.0, 1.0], [2.0, 2.0, 2.0, 1.0], [2.0, 2.0, 2.0, 1.0]),
    ('kct_w', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0),1.0);return float4(w,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kct_xy', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0),1.0);return float4(w.x,w.y,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kcr_w', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0),a.x);return float4(w,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kcr_xy', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0),a.x);return float4(w.x,w.y,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kcy_w', '', 'int i=(int)a.y;$2 w=$2(a.x,(i?3.0:5.0)).yx;return float4(w,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kcy_xy', '', 'int i=(int)a.y;$2 w=$2(a.x,(i?3.0:5.0)).yx;return float4(w.x,w.y,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kbr_w', '', 'int i=(int)a.y;$2 w={(i?3.0:5.0),1.0};return float4(w,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kbr_xy', '', 'int i=(int)a.y;$2 w={(i?3.0:5.0),1.0};return float4(w.x,w.y,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kbrr_w', '', 'int i=(int)a.y;$2 w={(i?3.0:5.0),a.x};return float4(w,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kbrr_xy', '', 'int i=(int)a.y;$2 w={(i?3.0:5.0),a.x};return float4(w.x,w.y,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('kel_w', '', 'int i=(int)a.y;$2 w=a.xy;w.x=(i?3.0:5.0);return float4(w,0,1);', [5.0, 0.5, 0.0, 1.0], [5.0, 0.5, 0.0, 1.0], [5.0, 0.5, 0.0, 1.0], [5.0, 0.5, 0.0, 1.0]),
    ('kel_xy', '', 'int i=(int)a.y;$2 w=a.xy;w.x=(i?3.0:5.0);return float4(w.x,w.y,0,1);', [5.0, 0.5, 0.0, 1.0], [5.0, 0.5, 0.0, 1.0], [5.0, 0.5, 0.0, 1.0], [5.0, 0.5, 0.0, 1.0]),
    ('knm_x', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);$2 w=$2(v,1.0);return float4(w.x,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('knm_m', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);$2 w=$2(v,1.0);return float4(w*a.x,0,1);', [5.0, 1.0, 0.0, 1.0], None, [2.0, 1.0, 0.0, 1.0], [2.0, 1.0, 0.0, 1.0]),
    ('knm_f', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);$2 w=$2(v,1.0);$ q=w.x;return float4(q,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('knmr_x', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);$2 w=$2(v,a.x);return float4(w.x,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('knmr_m', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);$2 w=$2(v,a.x);return float4(w*a.x,0,1);', [5.0, 1.0, 0.0, 1.0], None, [2.0, 1.0, 0.0, 1.0], None),
    ('knmr_f', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);$2 w=$2(v,a.x);$ q=w.x;return float4(q,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ksp_w', '', 'int i=(int)a.y;$2 w=(i?3.0:5.0);return float4(w,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ksp_x', '', 'int i=(int)a.y;$2 w=(i?3.0:5.0);return float4(w.x,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ksp_xy', '', 'int i=(int)a.y;$2 w=(i?3.0:5.0);return float4(w.x,w.y,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ksp_m', '', 'int i=(int)a.y;$2 w=(i?3.0:5.0);return float4(w*a.x,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ksp_f', '', 'int i=(int)a.y;$2 w=(i?3.0:5.0);$ q=w.x;return float4(q,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ktwo_w', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0),i?4.0:1.0);return float4(w,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('ktwo_xy', '', 'int i=(int)a.y;$2 w=$2((i?3.0:5.0),i?4.0:1.0);return float4(w.x,w.y,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0]),
    ('ks_r', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return float4(v,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ks_rr', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return float4(v,v,0,1);', [5.0, 5.0, 0.0, 1.0], [5.0, 5.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0], [2.0, 2.0, 0.0, 1.0]),
    ('ks_ra', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return float4(v,a.x,0,1);', [5.0, 1.0, 0.0, 1.0], [5.0, 1.0, 0.0, 1.0], [2.0, 1.0, 0.0, 1.0], [2.0, 1.0, 0.0, 1.0]),
    ('ks_r1', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return v;', [5.0, 5.0, 5.0, 5.0], [5.0, 5.0, 5.0, 5.0], [2.0, 2.0, 2.0, 2.0], [2.0, 2.0, 2.0, 2.0]),
    ('ks_rm', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return float4(v*a.x,0,0,1);', [5.0, 0.0, 0.0, 1.0], [5.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0], [2.0, 0.0, 0.0, 1.0]),
    ('ks_rp', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return float4(a.x+v,0,0,1);', [6.0, 0.0, 0.0, 1.0], [6.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0], [3.0, 0.0, 0.0, 1.0]),
    ('ks_rv', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return v*a;', [5.0, 2.5, 1.25, 7.5], [5.0, 2.5, 1.25, 7.5], [2.0, 1.0, 0.5, 3.0], [2.0, 1.0, 0.5, 3.0]),
    ('ks_ro', '', 'int i=(int)a.y;$ v=(i?3.0:5.0);return float4(0,v,0,1);', [0.0, 5.0, 0.0, 1.0], [0.0, 5.0, 0.0, 1.0], [0.0, 2.0, 0.0, 1.0], [0.0, 2.0, 0.0, 1.0]),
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
