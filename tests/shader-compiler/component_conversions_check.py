"""Every part of a constructor or an array list is converted to the target type.

int2(2.7, a.x) kept a.x with its fraction, fixed2(5, a.x) kept 5, and
bool q[2] = {2, a.x} kept both numbers, without a message.  The values are
those of the established compiler.
"""
import os
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

INPUT = [1.5, -2.25, 3.75, -4.5]
BOTH = ("fp", "vp")
# (name, helpers, body, value of r)
VALUES = [
    ("fixed2", "", "fixed2 q[2] = {2, -3, 1, 0}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100;", 81.999),
    ("fixed2 rt", "", "fixed2 q[2] = {a.x*2, a.w, 1, 0}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100;", 58),
    ("fixed", "", "fixed q[2] = {5, -5}; float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", -18.001),
    ("bool2", "", "bool2 q[2] = {1, -2, a.x, a.y}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 1111),
    ("bool2 0", "", "bool2 q[2] = {0, 0.5, a.x-1.5, 3}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 1010),
    ("bool", "", "bool q[2] = {2, a.x}; float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", 11),
    ("bool f", "", "bool q[2] = {0.5, 0}; float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", 1),
    ("int2", "", "int2 q[2] = {1.7, -1.7, a.x, a.y}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", -1909),
    ("int", "", "int q[3] = {1.7, -1.7, a.y}; float3 s = float3(q[0], q[1], q[2]); r = s.x+s.y*10+s.z*100;", -209),
    ("mix lanes", "", "bool2 q[2] = {a.xy, float2(0, 7)}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 1011),
    ("static bool", "static bool2 q[2]={2,0,3,4};", "float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 1101),
    ("static fixed", "static fixed2 q[2]={2,0,-3,1};", "float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 801.999),
    ("static int", "static int q[2]={2.7,-1.5};", "float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", -8),
    ("vec bool", "", "bool2 q = {2, a.x}; float2 s = q; r = s.x+s.y*10;", 11),
    ("vec int", "", "int2 q = {2.7, a.x}; float2 s = q; r = s.x+s.y*10;", 12),
    ("vec fixed", "", "fixed2 q = {2, -3}; float2 s = q; r = s.x+s.y*10;", -18.001),
    ("mat", "", "float2x2 q = {1, 2, a.x, 4}; r = q[0].y*10+q[1].x;", 21.5),
    ("nested", "", "bool2 q[2] = {{2, 0}, {a.x, a.y}}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 1101),
    ("whole", "", "bool2 q[2] = {float2(2, 0), a.xy}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 1101),
    ("assign", "", "bool q[2]; q[0] = 2; q[1] = a.x; float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", 11),
    ("assign2", "", "bool2 q[1]; q[0] = a.xy; float2 s = q[0]; r = s.x+s.y*10;", 11),
    ("assign fixed", "", "fixed q[1]; q[0] = 5; float s = q[0]; r = s;", 1.999),
    ("assign fixed2", "", "fixed2 q[1]; q[0] = fixed2(5, -7); float2 s = q[0]; r = s.x+s.y*10;", -18.001),
    ("int2()", "", "int2 q = int2(2.7, a.x); float2 s = q; r = s.x+s.y*10;", 12),
    ("int2{}", "", "int2 q = {2.7, a.x}; float2 s = q; r = s.x+s.y*10;", 12),
    ("int2{} c", "", "int2 q = {2.7, 3.7}; float2 s = q; r = s.x+s.y*10;", 32),
    ("int2{} rt", "", "int2 q = {a.x, a.y}; float2 s = q; r = s.x+s.y*10;", -19),
    ("int2{} assign", "", "int2 q; q = int2(2.7, a.x); float2 s = q; r = s.x+s.y*10;", 12),
    ("int3{v,s}", "", "int3 q = {a.xy, a.z}; float3 s = q; r = s.x+s.y*10+s.z*100;", 281),
    ("int3(v,s)", "", "int3 q = int3(a.xy, a.z); float3 s = q; r = s.x+s.y*10+s.z*100;", 281),
    ("uint2{}", "", "unsigned int2 q = {2.7, a.x}; float2 s = q; r = s.x+s.y*10;", 12),
    ("bool2{}", "", "bool2 q = {a.x, a.x-1.5}; float2 s = q; r = s.x+s.y*10;", 1),
    ("fixed2{} mix", "", "fixed2 q = {5, a.x}; float2 s = q; r = s.x+s.y*10;", 16.999),
    ("fixed2() mix", "", "fixed2 q = fixed2(5, a.x); float2 s = q; r = s.x+s.y*10;", 16.999),
    ("fixed2 arr mix", "", "fixed2 q[2] = {5, a.x, -3, a.y}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", -2433),
    ("float2{int}", "", "float2 q = {7/2, a.x}; float2 s = q; r = s.x+s.y*10;", 18),
    ("int arr v", "", "int2 q[2] = {float2(1.7, -1.7), a.xy}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", -1909),
    ("fixed arr v", "", "fixed2 q[2] = {float2(5, -7), float2(1, 0)}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100;", 81.999),
    ("float arr int v", "", "float2 q[2] = {int2(1, 2), int2(3, 4)}; float4 s = float4(q[0], q[1]); r = s.x+s.y*10+s.z*100+s.w*1000;", 4321),
    ("ctor arr", "", "bool q[2] = bool[2](2, a.x); float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", 11),
    ("uint arr", "", "unsigned int q[2] = {2.7, a.x}; float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", 12),
    ("const arr", "", "const bool q[2] = {2, 0}; float2 s = float2(q[0], q[1]); r = s.x+s.y*10;", 1),
    ("bool cond", "", "bool q[2] = {0.5, 0}; r = q[0]?3:4;", 3),
    ("bool not", "", "bool q[2] = {2, a.x}; r = (!q[0]?3:4)+(!q[1]?30:40);", 44),
    ("int4 mix", "", "int4 q = int4(a.xy, 1.7, a.z); float4 s = q; r = s.x+s.y*10+s.z*100+s.w*1000;", 3081),
    ("int in expr", "", "r = dot((float2)int2(a.x*3, a.z), float2(1, 10));", 34),
    ("int div", "", "int2 q = int2(a.x, a.z)/2; float2 s = q; r = s.x+s.y*10;", 10),
    ("int2 of ints", "", "int i = a.x; int2 q = int2(i, i+1); float2 s = q; r = s.x+s.y*10;", 21),
    ("int2 bools", "", "int2 q = int2(a.x>0, a.y>0); float2 s = q; r = s.x+s.y*10;", 1),
    ("uint neg", "", "unsigned int2 q = unsigned int2(-1, 2); r = q.y;", 2),
    ("int4 ternary", "", "int2 q = a.x>0?int2(a.x, a.z):int2(0, 0); float2 s = q; r = s.x+s.y*10;", 31),
    ("ret int2", "int2 g(float2 v){return int2(v.x,v.y);}", "float2 s = g(a.xz); r = s.x+s.y*10;", 31),
    ("swz idx", "", "float p[3] = {7, 8, 9}; int2 q = int2(1.7, 2.2); r = p[q.x]*10+p[q.y];", 89),
    ("elem idx", "", "float p[3] = {7, 8, 9}; int2 q[1] = {1.7, 2.2}; r = p[q[0].x]*10+p[q[0].y];", 89),
    ("fixed weights", "", "fixed w[2] = fixed[](0.13465834, 0.13051534); r = (a.x * w[0] + a.x * w[1]) * 1000;", 398.4375),
    # Constant parts stay constants, also unsigned ones.
    ("int3(v,s) idx", "", "float p[3] = {5, 6, 7}; int3 q = int3(float2(1.7, 0.2), 2); r = p[q.x]*10+p[q.z];", 67),
    ("int3(s,v) idx", "", "float p[3] = {5, 6, 7}; int3 q = int3(2.2, float2(1.7, 0.2)); r = p[q.x]*10+p[q.y];", 76),
    ("half part idx", "", "float p[3] = {5, 6, 7}; half2 h = half2(1.5, 2.5); int3 q = int3(h, 0); r = p[q.x]*10+p[q.y];", 67),
    ("uint part", "", "unsigned int3 q = unsigned int3(float2(1.7, -1.7), 2); r = q.y/65536;", 65535),
    ("uint scalar", "", "unsigned int2 q = unsigned int2(-1.7, 2); r = q.x/65536;", 65535),
    ("uint scalar rt", "", "unsigned int2 q = unsigned int2(-1.7, a.x); r = q.x/65536;", 65536),
    ("uint int rt", "", "unsigned int2 q = unsigned int2(-1, a.x); r = q.x/65536;", 65536),
    ("uint big", "", "unsigned int2 q = unsigned int2(3000000000, a.x); r = q.x/65536;", 45776),
    ("arr whole idx", "", "float p[3] = {5, 6, 7}; int2 q[1] = {float2(1.7, 2.2)}; r = p[q[0].x]*10+p[q[0].y];", 67),
    ("arr whole uint", "", "unsigned int2 q[1] = {float2(1.7, -1.7)}; r = q[0].y/65536;", 65535),
    ("arr flat uint", "", "unsigned int2 q[2] = {1, -1, a.x, 2}; r = q[0].y/65536;", 65535),
    ("arr scalar uint", "", "unsigned int q[2] = {-1, 2.5}; r = q[0]/65536+q[1];", 65537),
    ("bool part", "", "bool3 q = bool3(float2(0.5, 0), 2); r = dot((float3)q, float3(1, 10, 100));", 101),
    ("bool cond", "", "bool2 q = bool2(0.5, a.x-1.5); r = q.x?(q.y?1:2):3;", 2),
    ("fixed part", "", "fixed3 q = fixed3(float2(5, -5), a.x); float3 s = q; r = s.x+s.y*10+s.z*100;", 131.999),
    ("fixed half part", "", "half2 h = half2(5, 0.5); fixed3 q = fixed3(h, a.x); float3 s = q; r = s.x+s.y*10+s.z*100;", 156.999),
    ("fixed int part", "", "int2 h = int2(5, 1); fixed3 q = fixed3(h, a.x); float3 s = q; r = s.x+s.y*10+s.z*100;", 161.999),
    ("int of bool", "", "bool2 b = bool2(a.x, 0); int3 q = int3(b, 1.5); r = dot((float3)q, float3(1, 10, 100));", 101),
    ("uint int part", "", "unsigned int3 q = unsigned int3(int2(1, -2), a.x); r = q.y/65536;", 65536),
    ("int uint scalar", "", "int2 q = int2((unsigned int)-1, a.x); r = q.x+q.y*10;", 9),
    ("arr int uint", "", "int2 q[2] = {unsigned int2(-1, -2), a.xy}; r = q[0].x+q[0].y*10;", -21),
    ("arr whole idx2", "", "float p[3] = {5, 6, 7}; int2 q[2] = {float2(1.7, 0.2), a.xy}; r = p[q[0].x]*10+p[q[0].y];", 65),
    ("uint floor", "", "unsigned int2 q = unsigned int2(floor(a.x), ceil(a.z)); r = q.x+q.y*10;", 41),
    ("uint sign", "", "unsigned int2 q = unsigned int2(sign(a.x), sign(a.y)); r = q.x+q.y*10;", -9),
    ("uint scalar floor", "", "unsigned int q = floor(a.z); r = q;", 3),
    ("int = uint", "", "unsigned int k = 4294967295; int i = k; r = i;", -1),
    ("uint = int", "", "int i = -1; unsigned int k = i; r = k/65536;", 65535),
    ("int from uint", "", "unsigned int2 b = unsigned int2(3, 4); int3 q = int3(b, 1.5); r = dot((float3)q, float3(1, 10, 100));", 143),
    # A component read from the constructor itself is a constant; that of a
    # named vector is a run-time value.
    ("part x", "", "unsigned int k = 4294967295; int v = int2(k, a.x).x; r = (v==k?1:0)+(v<k?10:0);", 1),
    ("part y", "", "unsigned int k = 4294967295; int v = int2(a.x, k).y; r = (v==k?1:0)+(v<k?10:0);", 1),
    ("part [0]", "", "unsigned int k = 4294967295; int v = int2(k, a.x)[0]; r = (v==k?1:0)+(v<k?10:0);", 1),
    ("part of vec", "", "unsigned int k = 4294967295; int v = int3(unsigned int2(k, 1), a.x).x; r = (v==k?1:0)+(v<k?10:0);", 1),
    ("part int", "", "unsigned int k = 4294967295; int v = int2(-1, a.x).x; r = (v==k?1:0)+(v<k?10:0);", 1),
    ("part var", "", "unsigned int k = 4294967295; int2 w = int2(-1, a.x); int v = w.x; r = (v==k?1:0)+(v<k?10:0);", 10),
    ("part div", "", "int2 w = int2(7, a.x); r = w.x/2;", 3),
    ("part rt", "", "int2 w = int2(7, a.z); r = w.y/2;", 1),
    ("part bool", "", "bool2 w = bool2(5, a.x); r = w.x?3:4;", 3),
    ("part over", "", "int2 w = int2(7, a.z); w.x = a.z; r = w.x;", 3),
    ("part over2", "", "int2 w = int2(7, a.z); w.y = 9; r = w.x*10+w.y;", 79),
    ("part swz", "", "int3 w = int3(7, a.z, 2); r = w.zx.y*10+w.xz.y;", 72),
    ("splat", "", "int2 w = int2(a.x); r = w.y;", 1),
    ("uint part <", "", "unsigned int2 w = unsigned int2(3, a.x); int i = -1; r = i<w.x?1:2;", 2),
    ("int part of an unsigned vector", "", "float p[2] = {4, 7}; r = p[unsigned int2(1, a.x).x];", 7),
    ("the same by index", "", "float p[2] = {4, 7}; r = p[unsigned int2(a.x, 1)[1]];", 7),
    ("zero part", "", "float p[2] = {4, 7}; r = p[unsigned int2(0, a.x).x];", 4),
    ("true part", "", "float p[2] = {4, 7}; r = p[int2(true, a.x).x];", 7),
    ("false part", "", "float p[2] = {4, 7}; r = p[int2(false, a.x).x];", 4),
    ("true part of an unsigned vector", "", "float p[2] = {4, 7}; r = p[unsigned int2(true, a.x).x];", 7),
    # -0 becomes 0 in an unsigned int.
    ("sign of zero, ceil", "", "unsigned int q = ceil(a.y + 2); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, trunc", "", "unsigned int q = trunc(a.y + 2); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, sum", "", "unsigned int q = ceil(a.y + 2) + ceil(a.y + 2); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, choice", "", "unsigned int q = a.x > 0 ? ceil(a.y + 2) : 1; r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, min", "", "unsigned int q = min(-floor(a.y + 3), 1); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, max", "", "unsigned int q = max(-floor(a.y + 3), -1); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, product", "", "unsigned int q = (-floor(a.y + 3)) * 2; r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, sum of negated", "", "unsigned int q = -floor(a.y + 3) + (-floor(a.y + 3)); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, product of two", "", "unsigned int q = (-floor(a.y + 3)) * floor(a.y + 3); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, negated in a choice", "", "unsigned int q = a.x > 0 ? -floor(a.y + 3) : 1; r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, floor of -0", "", "unsigned int q = floor(ceil(a.y + 2)); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, int cast", "", "unsigned int q = (float)(int)ceil(a.y + 2); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, int cast of trunc", "", "unsigned int q = (float)(int)trunc(a.y + 2); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, logical and", "", "unsigned int q = (float)((false - true) && (a.y > 0)); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, plain int cast", "", "unsigned int q = (float)(int)(a.y + 2); r = 1.0 / float(q) < 0 ? 1 : 2;", 2),
    ("sign of zero, vector", "", "unsigned int2 q = ceil(a.xy / 4); float2 s = 1.0 / float2(q); r = (s.x < 0 ? 1 : 2) + (s.y < 0 ? 10 : 20);", 22),
    # -b is an int, although b + b is a bool: stored in a bool it is 0 or 1.
    ("negated bool, init", "", "bool s = -(a.x>0); r = s;", 1),
    ("negated bool, store", "", "bool s; s = -(a.x>0); r = s;", 1),
    ("negated bool, const", "", "bool s = -(true+true); r = s;", 1),
    ("negated bool, var", "", "bool b = a.x>0; bool s = -b; r = s;", 1),
    ("negated bool, neg neg", "", "bool s = -(-(a.x>0)); r = s;", 1),
    ("negated bool, sub", "", "bool s = false-(a.x>0); r = s;", -1),
    ("negated bool, sum", "", "bool s = (a.x>0)+(a.z>0); r = s;", 2),
    ("negated bool, neg sum", "", "bool s = -((a.x>0)+(a.z>0)); r = s;", 1),
    ("negated bool, sum neg", "", "bool s = -(a.x>0)+(a.z>0); r = s;", 0),
    ("negated bool, sum neg neg", "", "bool s = -(a.x>0)+-(a.z>0); r = s;", 1),
    ("negated bool, arg", "float g(bool s){return s;}", "r = g(-(a.x>0));", 1),
    ("negated bool, ret", "bool g(float x){return -(x>0);}", "r = g(a.x);", 1),
    ("negated bool, cast", "", "r = (float)(bool)(-(a.x>0));", 1),
    ("negated bool, float", "", "float s = -(a.x>0); r = s;", -1),
    ("negated bool, int", "", "int s = -(a.x>0); r = s;", -1),
    ("negated bool, direct", "", "r = -(a.x>0);", -1),
    ("negated bool, vec", "", "bool2 s = -(a.xz>0); r = s.x+s.y*10;", 11),
    ("negated bool, vec ctor", "", "bool2 s = bool2(-(a.x>0), a.x); r = s.x+s.y*10;", 11),
    ("negated bool, arr", "", "bool q[2] = {-(a.x>0), 1}; r = q[0]+q[1]*10;", 11),
    ("negated bool, elem", "", "bool q[2] = {0, 1}; q[0] = -(a.x>0); r = q[0];", 1),
    ("negated bool, member", "struct S{bool b;};", "S s; s.b = -(a.x>0); r = s.b;", 1),
    ("negated bool, comp", "", "bool s = true; s*=-(a.x>0); r = s;", 1),
    ("negated bool, eq", "", "bool s = -(a.x>0); r = s==true;", 1),
    ("negated bool, neg int", "", "int i = a.z; bool s = -i; r = s;", 1),
    ("negated bool, ov neg", "float g(int x){return 1;} float g(bool x){return 2;} float g(float x){return 3;}", "r = g(-(a.x>0));", 1),
    ("negated bool, ov sum", "float g(int x){return 1;} float g(bool x){return 2;} float g(float x){return 3;}", "r = g((a.x>0)+(a.z>0));", 2),
    ("negated bool, ov neg c", "float g(int x){return 1;} float g(bool x){return 2;} float g(float x){return 3;}", "r = g(-true);", 1),
    ("negated bool, ov vec", "float g(int2 x){return 1;} float g(bool2 x){return 2;}", "r = g(-(a.xz>0));", 1),
    ("negated bool, idx", "", "float p[2] = {5, 6}; r = p[-(false)];", 5),
    ("negated bool, ch num", "", "r = a.z>0?-(a.x>0):0;", -1),
    ("negated bool, and", "", "r = -(a.x>0)&&true;", 1),
    ("negated bool, def", "float g(bool s=-true){return s;}", "r = g();", 1),
    ("negated bool, lt u", "", "unsigned int k = 3; r = (-true<k)?1:2;", 2),
    ("negated bool, lt u v", "", "unsigned int k = 3; bool b = true; r = (-b<k)?1:2;", 2),
    ("negated bool, plus", "", "bool b = a.x>0; bool s = -b+-b; r = s;", 1),
    ("negated bool, minus b", "", "bool b = a.x>0; bool s = -b-b; r = s;", 1),
    ("negated bool, ret i", "int g(bool b){return -b;}", "r = g(a.x>0);", -1),
    ("negated bool, ret bb", "bool g(bool b){return -b;}", "r = g(a.x>0);", 1),
    ("negated bool, mat i", "", "bool s = -(a.x>0); float2x2 m = s; r = m[0].x;", 1),
    ("negated bool, comp int", "", "int i = 5; i+=-(a.x>0); r = i;", 4),
    ("negated bool, comp bool", "", "bool s = false; s+=-(a.x>0); r = s;", 1),
    ("negated bool, comp bool -", "", "bool s = true; s-=-(a.x>0); r = s;", 1),
    ("negated bool, swz", "", "bool s = (-(a.xz>0)).y; r = s;", 1),
    # -true is a constant, a negated bool vector is a run-time value.
    ("negated bool, vector next to unsigned", "", "unsigned int k = 1; bool2 s = (-bool2(true, false)) < k; r = s.x + s.y * 10;", 11),
    ("negated bool, the same as int2", "", "unsigned int k = 1; bool2 s = (-int2(1, 0)) < k; r = s.x + s.y * 10;", 10),
    ("negated bool, vector variable", "", "unsigned int k = 1; int2 v = -bool2(true, false); r = v.x < k;", 1),
    ("negated bool, component", "", "unsigned int k = 1; r = (-bool2(true, false)).x < k;", 1),
    ("negated bool, run-time unsigned", "", "unsigned int k = a.z; int2 v = -bool2(true, false); bool2 s = v < k; r = s.x + s.y * 10;", 11),
    ("negated bool, repeated scalar", "", "unsigned int k = 1; bool2 b = true; bool2 s = (-b) < k; r = s.x + s.y * 10;", 11),
    ("negated bool, vector equal to unsigned", "", "bool2 s = -bool2(true, false) == (unsigned int)-1; r = s.x + s.y * 10;", 0),
    ("negated bool, cast first", "", "unsigned int k = 1; bool2 s = -(int2)bool2(true, false) < k; r = s.x + s.y * 10;", 10),
    ("negated bool, component as index", "", "float q[3] = {3, 6, 9}; r = q[-bool2(true, false).x + 2];", 6),
]
# The first costs what the second does.
SAME_SIZE = [
    ("int3(float2(1.7, 0.2), 2)", "int3(1, 0, 2)"),
    ("unsigned int2(floor(a.x), floor(a.y))", "float2(floor(a.x), floor(a.y))"),
    ("unsigned int2(sign(a.x), sign(a.y))", "float2(sign(a.x), sign(a.y))"),
]
CASES = [(n, h + "|float r = 0; " + b + " return float4(r, a.x, 0, 1);", [w, 1.5, 0, 1], BOTH) for n, h, b, w in VALUES]
CASES.append(("negated bool, component of the vector as index",
              "float q[3] = {3, 6, 9}; return float4(q[(-bool2(true, false)).x + 2], 2, 3, 4);", "constant index", BOTH))


def main():
    if len(sys.argv) != 2:
        print("usage: component_conversions_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="component_conversions_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for name, body, want, stages in CASES:
            for stage in stages:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                own, _, code = body.rpartition("|")
                cg.write_text(f"{own}\nfloat4 main(float4 a : TEXCOORD0) : {semantic} {{ {code} }}\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30, env=env)
                got = problem = None
                if isinstance(want, str):
                    if r.returncode != 1 or out.exists() or want not in r.stderr:
                        problem = f"expected the refusal '{want}', rc={r.returncode} {r.stderr.strip()[:160]}"
                elif r.returncode or not out.is_file():
                    problem = f"rc={r.returncode} {r.stderr.strip()[:160]}"
                else:
                    try:
                        if stage == "vp":
                            got = vp_eval.evaluate(out.read_bytes(), {}, inputs={8: list(INPUT)}, binary32=True,
                                                   predication=True).get(0)
                        else:
                            got = fp_eval.evaluate(out.read_bytes(), {"TEX0": list(INPUT)})
                    except (fp_eval.Unmodelled, fp_eval.UndefinedValue, vp_eval.UndefinedValue) as exc:
                        problem = f"{type(exc).__name__}: {exc}"
                if problem is None and not isinstance(want, str) and (not got or None in got or
                                        not all(g == w or abs(g - w) <= 1e-3 * max(1, abs(w)) for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
        for stage in BOTH:
            for pair in SAME_SIZE:
                sizes = []
                for value in pair:
                    semantic = "COLOR" if stage == "fp" else "POSITION"
                    fill = ", 1" if "3(" in value else ", 0, 1"
                    cg.write_text(f"float4 main(float4 a : TEXCOORD0) : {semantic} {{ return float4({value}{fill}); }}\n", encoding="ascii")
                    out.unlink(missing_ok=True)
                    r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                       capture_output=True, text=True, timeout=30)
                    sizes.append(out.stat().st_size if r.returncode == 0 and out.is_file() else None)
                if sizes[0] and sizes[0] == sizes[1]:
                    passed += 1
                else:
                    failed += 1
                    print(f"FAIL {stage} size of {pair[0]}: {sizes}", file=sys.stderr)
    print(f"component-conversions: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
