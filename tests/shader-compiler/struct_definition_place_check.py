#!/usr/bin/env python3
"""Struct definitions where a type stands.

With a qualifier in front, with a variable inside a function, for a member or a
parameter, and without a name.  The numbers are those of the established compiler
for the inputs A and B, and it refuses the programs in REFUSED too.
"""
import random
import sys
from concurrent.futures import ThreadPoolExecutor

import struct_out_parameter_check as base

ROWS = [
    ('struct {float4 p;} g;',
     'return g.p*0+a;', [1, 2, 3, 4]),
    ('static struct {float4 p;float k;} g;',
     'g.p=a;g.k=2;return g.p*g.k;', [2, 4, 6, 8]),
    ('static struct {float4 p;float k;} g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('static struct V{float4 p;float k;} g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('static const struct V{float4 p;float k;} g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('const struct V{float4 p;float k;} g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('uniform struct V{float4 p;float k;} g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('struct V{float4 p;float k;} static g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('struct V{float4 p;float k;} const g={{1,2,3,4},5};',
     'return g.p+g.k;', [6, 7, 8, 9]),
    ('static struct V{float4 p;} g,h;',
     'g.p=a;h.p=b;return h.p-g.p;', [4, 4, 4, 4]),
    ('static struct V{float4 p;} g;V F(V x){x.p+=1;return x;}',
     'g.p=a;return F(g).p;', [2, 3, 4, 5]),
    ('static struct V{float4 p;} g[2];',
     'g[0].p=a;g[1].p=b;return g[1].p-g[0].p;', [4, 4, 4, 4]),
    ('static struct V{float4 p;float k;} g[2]={{{1,2,3,4},5},{{6,7,8,9},10}};',
     'return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('static struct {float4 p;} g[2];',
     'g[0].p=a;g[1].p=b;return g[1].p-g[0].p;', [4, 4, 4, 4]),
    ('struct {float4 p;};',
     'return a;', [1, 2, 3, 4]),
    ('typedef struct {float4 p;} T;',
     'T v;v.p=a;return v.p;', [1, 2, 3, 4]),
    ('typedef struct V{float4 p;} T;',
     'T v;v.p=a;V w=v;return w.p;', [1, 2, 3, 4]),
    ('static struct {float4 p;} g;static struct {float4 p;} h;',
     'g.p=a;h.p=b;return g.p+h.p;', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;float k;} v;v.p=a;v.k=1;return v.p+v.k;', [2, 3, 4, 5]),
    ('',
     'struct V{float4 p;float k;};V v;v.p=a;v.k=1;return v.p+v.k;', [2, 3, 4, 5]),
    ('',
     'struct V{float4 p;float k;} v={a,1};return v.p+v.k;', [2, 3, 4, 5]),
    ('',
     'struct {float4 p;float k;} v={a,1};return v.p+v.k;', [2, 3, 4, 5]),
    ('',
     'struct V{float4 p;float k;} v={a,1},w=v;return w.p+v.k;', [2, 3, 4, 5]),
    ('',
     'struct V{float4 p;float k;} v[2];v[0].p=a;v[1].p=b;return v[1].p-v[0].p;', [4, 4, 4, 4]),
    ('',
     'static struct V{float4 p;} v;v.p=a;return v.p;', [1, 2, 3, 4]),
    ('',
     'const struct V{float4 p;float k;} v={a,1};return v.p+v.k;', [2, 3, 4, 5]),
    ('struct V{float4 q;};',
     'struct V{float4 p;} v;v.p=a;return v.p;', [1, 2, 3, 4]),
    ('struct V{float4 q;};',
     '{struct V{float4 p;} v;v.p=a;}V w;w.q=b;return w.q;', [5, 6, 7, 8]),
    ('float4 F(float4 x){struct V{float4 p;} v;v.p=x;return v.p;}',
     'struct V{float4 q;} v;v.q=F(a);return v.q;', [1, 2, 3, 4]),
    ('',
     'for(int i=0;i<2;i++){struct V{float4 p;} v;v.p=a;b+=v.p;}return b;', [7, 10, 13, 16]),
    ('struct O{struct I{float4 p;} i;float k;};',
     'O o;o.i.p=a;o.k=1;return o.i.p+o.k;', [2, 3, 4, 5]),
    ('struct O{struct {float4 p;} i;float k;};',
     'O o;o.i.p=a;o.k=1;return o.i.p+o.k;', [2, 3, 4, 5]),
    ('struct V{float4 p;} F(float4 x){V v;v.p=x;return v;}',
     'return F(a).p;', [1, 2, 3, 4]),
    ('static const int n=3;',
     'struct V{float q[n];} v;v.q[2]=a.x;return v.q[2];', [1, 1, 1, 1]),
    ('',
     'struct V{float4 p;};struct W{V v;float k;};W w;w.v.p=a;w.k=1;return w.v.p+w.k;', [2, 3, 4, 5]),
    ('',
     'struct V{float4 p;};struct W{float V;} w;w.V=2;return w.V*a;', [2, 4, 6, 8]),
    ('struct V{float4 q;};',
     'V w;w.q=a;struct V{float4 p;} v;v.p=w.q;return v.p;', [1, 2, 3, 4]),
    ('struct V{float4 q;};',
     'struct W{V x;} v;v.x.q=a;return v.x.q;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};return a;', [1, 2, 3, 4]),
    ('float4 F(struct V{float4 p;} v){return v.p;}',
     'V w;w.p=a;return F(w);', [1, 2, 3, 4]),
    ('float4 F(struct {float4 p;} v){return v.p;}',
     'return a;', [1, 2, 3, 4]),
    ('struct O{struct I{float4 p;} i;I j;};',
     'O o;o.i.p=a;o.j.p=b;return o.j.p-o.i.p;', [4, 4, 4, 4]),
    ('struct O{struct {float4 p;};float k;};',
     'O o;o.k=1;return o.k*a;', [1, 2, 3, 4]),
    ('struct O{struct I{float4 p;};float k;};',
     'O o;o.k=1;return o.k*a;', [1, 2, 3, 4]),
    ('struct I{float4 q;};struct O{struct I{float4 p;} i;};',
     'I o;o.q=a;return o.q;', [1, 2, 3, 4]),
    ('typedef struct O{struct I{float4 p;} i;} T;',
     'T o;o.i.p=a;return o.i.p;', [1, 2, 3, 4]),
    ('',
     'struct V;struct V{float4 p;} v;v.p=a;return v.p;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 V=b;return V+a;}', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++)b+=a;return b;', [7, 10, 13, 16]),
    ('',
     'struct V{float4 p;};{float4 V=b;b=V.xxxx;}V x={a};return x.p+b;', [6, 7, 8, 9]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++)b+=a;V x={a};return x.p+b;', [8, 12, 16, 20]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++){b+=a;}V x;x.p=a;return x.p+b;', [8, 12, 16, 20]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++)if(a.x<0)b+=a;else b+=1;V x;x.p=a;return x.p+b;', [8, 10, 12, 14]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++)for(int j=0;j<2;j++)b+=a;V x;x.p=a;return x.p+b;', [10, 16, 22, 28]),
    ('',
     'struct V{float4 p;};{float4 x=a,V=b;return V+x;}', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};{V V;V.p=a;return V.p;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 const V=b;return V+a;}', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};{float V[2]={1,2};return a*V[1];}', [2, 4, 6, 8]),
    ('',
     'struct V{float4 p;};{V x;x.p=a;float4 V=x.p;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 V=b;{V+=a;}return V;}', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};{float4 V=b;{struct V{float4 q;} w;w.q=a;b=w.q;}return V+b;}', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};struct W{float V;} w;w.V=1;V x;x.p=a*w.V;return x.p;', [1, 2, 3, 4]),
    ('float4 V(float4 x){return x*2;}',
     '{struct V{float4 p;};}return V(a);', [2, 4, 6, 8]),
    ('static float4 V={1,1,1,1};',
     '{struct V{float4 p;};V x;x.p=a;b=x.p;}return b+V;', [2, 3, 4, 5]),
    ('',
     'struct V v;struct V{float4 q;} w;v.q=a;return v.q;', [1, 2, 3, 4]),
    ('struct V{float4 p;};',
     'struct V v;struct V{float4 q;} w;v.p=a;return v.p;', [1, 2, 3, 4]),
    ('struct V{float4 p;};',
     'struct V;struct V{float4 q;} w;w.q=a;return w.q;', [1, 2, 3, 4]),
    ('',
     '{struct V v;struct V{float4 q;} w;v.q=a;b=v.q;}return b;', [1, 2, 3, 4]),
    ('float4 F(float4 V){{struct V{float4 p;} v;v.p=1;b=v.p;}return V;}',
     'return a;', [1, 2, 3, 4]),
    ('float4 F(float4 V){float4 c;{struct V{float4 p;} v;v.p=1;c=v.p;}return V+c;}',
     'return F(a);', [2, 3, 4, 5]),
    ('',
     'struct V{float4 q;};{struct V v;struct V{float4 p;};v.q=a;b=v.q;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 q;};{struct V;struct V{float4 p;} v;v.p=a;b=v.p;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V;struct V;struct V{float4 p;} v;v.p=a;return v.p;', [1, 2, 3, 4]),
    ('',
     'struct V x;struct V;struct V y;struct V{float4 p;} v;v.p=a;x=v;y=x;return y.p;', [1, 2, 3, 4]),
    ('struct V{float4 q;};',
     'struct V;struct V x;struct V{float4 p;} v;x.p=a;return x.p;', [1, 2, 3, 4]),
    ('struct V{float4 q;};',
     'struct V x;struct V;struct V{float4 p;} v;x.q=a;return x.q;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 q;};{struct V{float4 p;};{struct V x;struct V{float r;} y;x.p=a;y.r=1;b=x.p+y.r;}}return b;', [2, 3, 4, 5]),
    ('',
     'struct COLOR{float4 p;} c;c.p=a;return c.p;', [1, 2, 3, 4]),
    ('struct O{struct TEXCOORD{float4 p:TEXCOORD;} x;float4 y:TEXCOORD1;};float4 F(O o){return o.x.p+o.y;}',
     'O o;o.x.p=a;o.y=b;return F(o);', [6, 8, 10, 12]),
    ('struct O{struct TEXCOORD1{float4 p;} x;float4 y:TEXCOORD1;};float4 F(O o){return o.x.p+o.y;}',
     'O o;o.x.p=a;o.y=b;return F(o);', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};{struct V v;struct V{float p;};v.p=a;b=v.p;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct V v;struct V{int p;};v.p=a;b=v.p;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct V v;struct V{bool p;};v.p=a;b=v.p;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 V=b;{struct V v;struct V{float p;};v.p=a;b=v.p;}}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 V=b;{struct V v;v.p=a;b=v.p+V;}}return b;', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};{float4 V=b;{struct V{float4 q;} v;V w;w.q=a;v=w;b=v.q;}b+=V;}return b;', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++){struct V v;v.p=a;b+=v.p*V;}return b;', [6, 8, 10, 12]),
    ('',
     'struct V{float4 p;};for(int V=0;V<2;V++){struct V v;struct V{float p;};v.p=a;b+=v.p;}return b;', [7, 10, 13, 16]),
    ('',
     'struct V{float4 p;};{float4 V=b;{struct V v;struct V{float p;};V w;v.p=a;w.p=b.x;b=v.p+w.p;}}return b;', [6, 7, 8, 9]),
    # Controls for the duplicate rows: one name in two structs, and a member of
    # the same name as a nested struct's member.
    ('',
     'struct A{float4 p;};struct B{float4 p;};A x;B y;x.p=a;y.p=b;return x.p+y.p;', [6, 8, 10, 12]),
    ('',
     'struct O{float4 p;struct I{float4 p;} i;} o;o.i.p=a;return o.i.p;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 V;} v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('struct S{float4 p;float4 P;};struct T{float4 p;};',
     'S s;T t;s.p=a;s.P=b;t.p=a;return s.p+s.P+t.p;', [7, 10, 13, 16]),
    # A qualifier behind the type: V is a name there, not the tag.
    ('',
     'struct V{float4 uniform V;};V v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 in V;};V v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 out V;};V v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 inout V;};V v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 static V;};V v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 const uniform V;};V v;v.V=a;return v.V;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 in V=a;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 out V=a;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 inout V=a;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 const V=a;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 static V=a;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{float4 static const V=a;return V;}', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{static V v;v.p=a;return v.p;}', [1, 2, 3, 4]),
    # So it is behind the definition of another struct.
    ('',
     'struct V{float4 p;};struct Y{struct I{float4 q;} V;};Y y;y.V.q=a;return y.V.q;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct I{float4 q;} V;V.q=a;b=V.q;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct{float4 q;} V;V.q=a;b=V.q;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct I{float4 q;} x,V;V.q=a;b=V.q;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct I{float4 q;} V={a};b=V.q;}V v;v.p=b;return v.p;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct I{float4 q;} V[2];V[1].q=a;b=V[1].q;}return b;', [1, 2, 3, 4]),
    ('',
     'struct V{float4 p;};{struct I{float4 q;} V;V.q=a;struct V w;w.p=V.q;b=w.p;}return b;', [1, 2, 3, 4]),
]
REFUSED = [
    ('static struct V{float4 p;};',
     'V v;v.p=a;return v.p;', None),
    ('struct V{float4 q;};',
     '{struct V{float4 p;} v;v.p=a;}V w;w.p=b;return w.p;', None),
    ('',
     'if(a.x>0){struct V{float4 p;} v;v.p=a;b=v.p;}V w;w.p=b;return w.p;', None),
    ('struct O{struct I{float4 p;} i;float k;};',
     'I o;o.p=a;return o.p;', None),
    ('struct V{float4 q;};',
     'struct V{V x;} v;v.x.q=a;return v.x.q;', None),
    ('',
     'if(b.x>0)struct V{float4 p;} v;return a;', None),
    ('',
     'struct V{float4 p;};struct V{float4 q;};return a;', None),
    ('struct V{float4 p;};static struct V{float4 q;} g;',
     'return a;', None),
    ('',
     'return ((struct V{float4 p;})a).p;', None),
    ('',
     'struct V{float4 p;} V;V.p=a;return V.p;', None),
    ('',
     'struct V{float4 p;};float4 V=a;return V;', None),
    ('',
     'struct V{float4 p;};struct W{float V;V x;} w;w.x.p=a;return w.x.p;', None),
    ('float4 V(float4 x){return x*2;}',
     'struct V{float4 p;};return V(a);', None),
    ('static float4 V={1,1,1,1};',
     'struct V{float4 p;};return a+V;', None),
    ('struct V{float4 p;};',
     'struct V v;struct V{float4 q;} w;v.q=a;return v.q;', None),
    ('struct V{float4 p;};',
     'struct V;V w;w.p=a;return w.p;', None),
    ('',
     'struct V v;{struct V{float4 q;} w;}v.q=a;return v.q;', None),
    ('',
     'V v;struct V{float4 q;} w;v.q=a;return v.q;', None),
    ('struct O{struct I{float4 p;} i;float4 I;};',
     'O o;o.i.p=a;o.I=b;return o.i.p+o.I;', None),
    ('float4 F(float4 V){{struct V{float4 p;} v;v.p=V;return v.p;}}',
     'return a;', None),
    ('',
     'struct V{float4 q;};{struct V v;struct V{float4 p;};v.p=a;b=v.p;}return b;', None),
    ('struct V{float4 q;};',
     'struct V x;struct V;struct V{float4 p;} v;x.p=a;return x.p;', None),
    ('',
     'struct V{float4 q;};V v=a.x>0?V(a):V(b);return v.q;', None),
]
# Two members of one name in one struct.  Each of these must be refused with
# the name of the member in the message, so that a row refused for another
# reason - a syntax error, a missing return - does not pass here.
DUPLICATES = [
    ('struct S{float4 p;float4 p;};',
     'return a;', 'p'),
    ('',
     'struct S{float4 p;float4 p;};return a;', 'p'),
    ('struct S{float4 p,p;};',
     'return a;', 'p'),
    ('',
     'struct S{float4 p,p;};return a;', 'p'),
    ('struct S{float4 p,q,p;};',
     'return a;', 'p'),
    ('',
     'struct S{float4 p,q,p;};return a;', 'p'),
    ('',
     'struct V{float4 p;float4 p;} v;return v.p;', 'p'),
    ('',
     'struct V{float4 p;float4 p;};struct V v;v.p=a;return v.p;', 'p'),
    ('',
     'typedef struct V{float4 p;float4 p;} T;return a;', 'p'),
    ('',
     'typedef struct{float4 p;float4 p;} T;return a;', 'p'),
    ('',
     'struct V{float p;float2 p;};return a;', 'p'),
    ('',
     'struct V{float4 p;float4 p[2];};return a;', 'p'),
    ('',
     'struct V{float4 p;float p;};return a;', 'p'),
    ('',
     'struct V{float4 p;float4 p:TEXCOORD1;};return a;', 'p'),
    ('',
     'struct V{float4 p;float4 p;float4 q;};return a;', 'p'),
    ('',
     'struct O{struct I{float4 p;float4 p;} i;};return a;', 'p'),
    ('',
     'struct O{struct I{float4 p;} i;float4 i;};return a;', 'i'),
    ('',
     'struct V{float4 uniform V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 in V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 out V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 inout V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 const V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 static V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 static const V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 const uniform V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 uniform V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 in V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 out V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 inout V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 const V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 static V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 static const V,V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct X{float4 const uniform V,V;};return a;', 'V'),
    ('',
     'struct V{float4 V;float4 uniform V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct Y{struct I{float4 q;} V;float4 V;};return a;', 'V'),
    ('',
     'struct V{float4 p;};struct Y{struct I{float4 q;} V,V;};return a;', 'V'),
    ('float4 F(float4 x){struct V{float4 p;float4 p;} v;return v.p;}',
     'return a;', 'p'),
]


# A definition as an entry parameter: the names behind ':' are semantics.
ENTRIES = [
    ("struct A{struct TEXCOORD{float4 p:TEXCOORD;} x;float4 y:TEXCOORD1;} a", "return a.x.p+a.y;"),
    ("struct A{struct TEXCOORD1{float4 p:TEXCOORD0;} x;float4 y:TEXCOORD1;} a", "return a.x.p+a.y;"),
]


class Scopes:
    """A random function body with nested struct tags, and its twin.

    The twin has every struct at file scope under a name of its own and every
    variable under a name of its own, so it needs no scope rule at all."""
    TAGS = "VWX"

    def __init__(self, seed):
        self.random = random.Random(seed)
        self.structs, self.count = [], 0
        self.body = self.block([{}], 0)

    def name(self, letter):
        self.count += 1
        return "%s%d" % (letter, self.count)

    @staticmethod
    def find(scopes, tag):
        return next((scope[tag] for scope in reversed(scopes) if tag in scope), None)

    def define(self, scopes, tag):
        """The members of a new struct, some of them of a struct known here."""
        twin, member = self.name("S"), self.name("m")
        known = [t for t in self.TAGS if t != tag and (self.find(scopes, t) or "v")[0] == "S"]
        first = "float4 %s;" % member
        fields = [first, first]
        if known and self.random.random() < .4:
            inner = self.random.choice(known)
            other = self.name("m")
            fields = [first + "%s %s;" % (inner, other), first + "%s %s;" % (self.find(scopes, inner), other)]
        scopes[-1][tag] = scopes[-1]["struct " + tag] = twin
        self.structs.append((twin, member, "struct %s{%s};" % (twin, fields[1])))
        return "struct %s{%s}" % (tag, fields[0]), twin

    def member(self, twin):
        return next(member for name, member, _ in self.structs if name == twin)

    def use(self, variable, twin):
        field = "%s.%s" % (variable, self.member(twin))
        return "%s=a*%d;b+=%s.yzwx;" % (field, self.random.randint(2, 9), field)

    def block(self, scopes, depth):
        ours, twin = "", ""
        for _ in range(self.random.randint(2, 5)):
            tag, kind = self.random.choice(self.TAGS), self.random.random()
            # A variable hides V, but not struct V.
            explicit = self.random.choice(["", "struct "])
            known, struct = self.find(scopes, explicit + tag), self.find(scopes, "struct " + tag)
            new, variable = tag not in scopes[-1], self.name("x")
            if new and kind < .2:
                text, name = self.define(scopes, tag)
                ours += text + ";"
            elif new and kind < .35:
                text, name = self.define(scopes, tag)
                use = self.use(variable, name)
                ours += "%s %s;%s" % (text, variable, use)
                twin += "%s %s;%s" % (name, variable, use)
            elif new and struct is None and kind < .5:
                # Used before its definition in the same block.
                text, name = self.define(scopes, tag)
                use = self.use(variable, name)
                ours += "struct %s %s;%s;%s" % (tag, variable, text, use)
                twin += "%s %s;%s" % (name, variable, use)
            elif new and kind < .55:
                text, name = self.define(scopes, tag)
                use = self.use(variable, name)
                ours += "struct %s;struct %s %s;%s;%s" % (tag, tag, variable, text, use)
                twin += "%s %s;%s" % (name, variable, use)
            elif known and known[0] == "S" and kind < .75:
                use = self.use(variable, known)
                ours += "%s%s %s;%s" % (explicit, tag, variable, use)
                twin += "%s %s;%s" % (known, variable, use)
            elif new and depth and kind < .85:
                scopes[-1][tag] = variable
                ours += "float4 %s=b.wzyx;b+=%s*a;" % (tag, tag)
                twin += "float4 %s=b.wzyx;b+=%s*a;" % (variable, variable)
            elif kind < .9:
                inner = "", ""
                if struct:
                    other = self.name("x")
                    use = self.use(other, struct)
                    inner = "struct %s %s;%s" % (tag, other, use), "%s %s;%s" % (struct, other, use)
                ours += "for(int %s=0;%s<2;%s++){b+=a*%s;%s}" % ((tag,) * 4 + (inner[0],))
                twin += "for(int %s=0;%s<2;%s++){b+=a*%s;%s}" % ((variable,) * 4 + (inner[1],))
            elif depth < 3:
                inner = self.block(scopes + [{}], depth + 1)
                ours += "{%s}" % inner[0]
                twin += "{%s}" % inner[1]
        return ours, twin

    def programs(self, result):
        head = "float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%sreturn b;}\n"
        return head % (result, self.body[0]), "".join(s[2] for s in self.structs) + "\n" + head % (result, self.body[1])


def same(job):
    seed, stage, result = job
    text, twin = Scopes(seed).programs(result)
    ours, want = (base.compile_program(sys.argv[1], stage, t) for t in (text, twin))
    if ours[0] == want[0] == 0 and ours[1] and ours[1] == want[1]:
        return None
    return "seed %d %s: %s\n  %s\n  twin %s" % (seed, stage, (ours[2] or want[2]).strip()[:200], text, twin)


def duplicates():
    """One job per duplicate row and stage: refused, exit 1, no file, and the
    message names the member."""
    jobs = []
    for stage, result in (("fp", "COLOR"), ("vp", "POSITION")):
        for scope, body, member in DUPLICATES:
            text = "%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%s}\n" % (scope, result, body)
            jobs.append((sys.argv[1], stage, text, None, member))
    with ThreadPoolExecutor(2) as pool:
        problems = list(pool.map(duplicate_job, jobs))
    return ["%s %s: %s" % (*item[1:3], problem) for item, problem in zip(jobs, problems) if problem]


def duplicate_job(item):
    compiler, stage, text, _unused, member = item
    status, blob, message = base.compile_program(compiler, stage, text)
    if status != 1 or blob is not None:
        return "want exit 1 and no file, exit %d" % status
    if "the name '%s' is already defined" % member not in message:
        return "want the name '%s' in the message: %s" % (member, message.strip()[-160:])
    return None


def main():
    jobs = []
    for stage, result in (("fp", "COLOR"), ("vp", "POSITION")):
        for scope, body, want in ROWS + REFUSED:
            text = "%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%s}\n" % (scope, result, body)
            jobs.append((sys.argv[1], stage, text, [want] if want else None, body))
    for entry, body in ENTRIES:
        jobs.append((sys.argv[1], "fp", "float4 main(%s):COLOR{%s}\n" % (entry, body), [[6, 8, 10, 12]], body))
    failed = base.report("struct-definition-place", jobs)
    duplicate_failures = duplicates()
    pairs = [(seed, stage, result) for seed in range(200) for stage, result in (("fp", "COLOR"), ("vp", "POSITION"))]
    with ThreadPoolExecutor(2) as pool:
        problems = [problem for problem in pool.map(same, pairs) if problem]
    print("\n".join(problems[:5]))
    print("struct-definition-scopes: %d pairs, %d failures" % (len(pairs), len(problems)))
    print("\n".join(duplicate_failures[:20]))
    print("struct-duplicate-members: %d rows, %d failures" % (len(DUPLICATES) * 2, len(duplicate_failures)))
    return 1 if failed or problems or duplicate_failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
