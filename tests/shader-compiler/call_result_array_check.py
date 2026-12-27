#!/usr/bin/env python3
"""Array members read straight off the struct that a function returns.

`f(x).q[i]`, and `f(x).q` as a value to copy or as an argument.  The function
is called once, before the index is evaluated.  The numbers are those of the
established compiler.
"""
import sys

import struct_out_parameter_check as base

D = 'struct S{float4 p;float4 q[2];};struct O{S s;float k;};static float c=1;\n'
G = 'S G(float4 x){S t;t.p=x;t.q[0]=x+1;t.q[1]=x+2;return t;}'
C = 'S C(float4 x){c=c*2+1;S t;t.p=x;t.q[0]=x+c;t.q[1]=x+10*c;return t;}'
A = [1, 2, 3, 4]
B = [5, 6, 7, 8]


def f(value):
    return [float(value(x, y)) for x, y in zip(A, B)]


ROWS = [
    ('S G(S t){t.q[1]=t.q[1]*2;return t;}','S z;z.p=a;z.q[0]=a;z.q[1]=b;return G(z).q[1];',f(lambda a,b:2*b)),
    (G,'return G(a).q[1]+G(b).q[0]*10;',f(lambda a,b:a+2+10*(b+1))),
    (G,'return G(G(a).q[1]).q[0];',f(lambda a,b:a+3)),
    (G,'return G(a).q[1].wzyx;',[6,5,4,3]),
    (G,'return float4(G(a).q[1][2],G(b).q[0].xy,1);',[5,6,7,1]),
    (C,'float4 r=C(a).q[0]+C(b).q[1];return r+c*100;',f(lambda a,b:a+3+b+70+700)),
    (C,'float4 r=C(a).q[1];r+=C(b).q[0];return r+c*100;',f(lambda a,b:a+30+b+7+700)),
    (C,'float4 r=0;for(int i=0;i<2;i++)r+=C(a).q[i];return r+c*100;',f(lambda a,b:2*a+3+70+700)),
    (C,'float4 r=a;if(a.x<-9)r=C(b).q[1];return r+c;',f(lambda a,b:a+1)),
    (C,'float4 r=a;if(a.x>-9)r=C(b).q[1];return r+c;',f(lambda a,b:b+30+3)),
    (C,'int i=0;float4 r=C(a).q[i++];return r+i*100+c*10;',f(lambda a,b:a+3+100+30)),
    (G+'O H(float4 x){O o;o.s=G(x);o.k=5;return o;}','return H(a).s.q[1]+H(b).k;',f(lambda a,b:a+7)),
    (G+'float4 F(float4 x){return G(x).q[1]*2;}','return F(a)+F(b);',f(lambda a,b:2*(a+b)+8)),
    (G,'float4 m[2]=G(a).q;return m[0]+m[1]*10;',f(lambda a,b:a+1+10*(a+2))),
    (G,'float4 m[2];m=G(a).q;return m[0]+m[1]*10;',f(lambda a,b:a+1+10*(a+2))),
    (G+'float4 T(float4 m[2]){return m[0]+m[1]*10;}','return T(G(a).q);',f(lambda a,b:a+1+10*(a+2))),
    # A component of a vector: one call as well.
    (C,'float r=C(a).p[1];return r+c*100;',[302]*4),
    (C,'float r=C(a).p.yx[0];return r+c*100;',[302]*4),
    (C,'float r=C(a).p.y;return r+c*100;',[302]*4),
    (C,'float r=C(a).q[0][1];return r+c*100;',[305]*4),
    (C,'float r=C(a).q[1].zw[1];return r+c*100;',[334]*4),
    ('struct M{float2x2 m;float2x2 n[2];};M N(float4 x){c=c*2+1;M t;t.m[0]=x.xy;t.m[1]=x.zw;t.n[0]=t.m;t.n[1][0]=x.wz;t.n[1][1]=x.yx;return t;}','float r=N(a).m[1][0];return r+c*100;',[303]*4),
    ('struct M{float2x2 m;float2x2 n[2];};M N(float4 x){c=c*2+1;M t;t.m[0]=x.xy;t.m[1]=x.zw;t.n[0]=t.m;t.n[1][0]=x.wz;t.n[1][1]=x.yx;return t;}','float2 r=N(a).m[1];return r.xyxy+c*100;',[303,304,303,304]),
    ('struct M{float2x2 m;float2x2 n[2];};M N(float4 x){c=c*2+1;M t;t.m[0]=x.xy;t.m[1]=x.zw;t.n[0]=t.m;t.n[1][0]=x.wz;t.n[1][1]=x.yx;return t;}','float2 r=N(a).n[1][0];return r.xyxy+c*100;',[304,303,304,303]),
    ('float I(float4 x){c=c*2;return x.x;}'+C,'return C(a).q[(int)I(0)]+c*100;',[604,605,606,607]),
    ('S K(float4 x){S t;t.p=x;t.q[0]=x;t.q[1]=2*x;if(x.x>3)t.q[1]=7;return t;}','return K(a).q[1]+K(b).q[1];',f(lambda a,b:2*a+7)),
    (G+'float4 F(float4 x){float4 m[2]=G(x).q;return m[0]*m[1];}float4 E(float4 x){return F(x)+G(F(x)).q[0];}','return E(a);',f(lambda a,b:2*(a+1)*(a+2)+1)),
    (G+'float4 T(float4 m[2],float4 n[2]){m[0]+=n[1];return m[0]+m[1]*10;}','return T(G(a).q,G(b).q);',f(lambda a,b:a+1+b+2+10*(a+2))),
    (C,'float4 m[2]=C(a).q;m=C(m[0]).q;return m[0]+c*100;',f(lambda a,b:a+3+7+700)),
    ('float I(float4 m[2],float z){return m[1].x*z;}'+C,'return I(C(a).q,c)+c*1000;',[3093]*4),
    (G,'S z=G(a);z.q=G(b).q;return z.q[1]+z.p*10;',f(lambda a,b:b+2+10*a))]


def main():
    jobs = []
    for functions, body, want in ROWS:
        for stage, result in (("fp", "COLOR"), ("vp", "POSITION")):
            text = "%s%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%s}\n" % (D, functions, result, body)
            jobs.append((sys.argv[1], stage, text, [want], body))
    return base.report("call-result-array", jobs)


if __name__ == "__main__":
    raise SystemExit(main())
