#!/usr/bin/env python3
"""Arrays of structs with values at file scope.

static, const and uniform ones, read, written, copied and passed to functions.
The numbers are those of the established compiler for the inputs A and B.
"""
import sys

import struct_out_parameter_check as base

D = 'struct P{float4 p;float k;};struct Q{P s;float2 t[2];};\n'
V = '{{{1,2,3,4},5},{{6,7,8,9},10}}'
ROWS = [
    ('static P g[2]=' + V + ';',
     'return g[0].p+g[1].k;', [11, 12, 13, 14]),
    ('static const P g[2]=' + V + ';',
     'return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('const P g[2]=' + V + ';',
     'return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('P g[2]=' + V + ';',
     'return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('uniform P g[2]=' + V + ';',
     'return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('static P g[]=' + V + ';',
     'return g[1].p;', [6, 7, 8, 9]),
    ('static P g[2]=' + V + ';',
     'g[1].p+=a;g[0].k=7;return g[1].p+g[0].k;', [14, 16, 18, 20]),
    ('static P g[2]=' + V + ';void W(){g[1].p=9;}',
     'W();return g[1].p+g[0].p;', [10, 11, 12, 13]),
    ('static P g[2]=' + V + ';',
     'float4 r=0;for(int i=0;i<2;i++)r+=g[i].p*g[i].k;return r;', [65, 80, 95, 110]),
    ('static const P g[2]=' + V + ';',
     'P z=g[1];return z.p+z.k;', [16, 17, 18, 19]),
    ('static const P g[2]=' + V + ';float4 F(P x){return x.p*x.k;}',
     'return F(g[1]);', [60, 70, 80, 90]),
    ('static P g[2]=' + V + ';static float m=g[1].k;',
     'return m;', [10, 10, 10, 10]),
    ('static Q g[2]={{{{1,2,3,4},5},{{1,2},{3,4}}},{{{6,7,8,9},10},{{5,6},{7,8}}}};',
     'return g[1].s.p+g[0].t[1].xyxy;', [9, 11, 11, 13]),
    ('static P e={{1,2,3,4},5};static P g[2]={e,e};',
     'return g[1].p+g[0].k;', [6, 7, 8, 9]),
    ('static P g[2]={P(float4(1,2,3,4),5),P(float4(6,7,8,9),10)};',
     'return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('static P g[2];',
     'g[0].p=a;g[1].p=b;return g[0].p+g[1].p*10;', [51, 62, 73, 84]),
    ('static P g[2]=' + V + ';float4 R(){return g[1].p;}',
     'P g[2];g[0].p=a;g[1].p=b;return R()+g[1].p*10;', [56, 67, 78, 89]),
    ('static P g[2]=' + V + ';float4 R(){return g[1].p;}void W(){g[1].p=R()+1;}void X(P g){g.p=3;W();}',
     'float4 g=a;P z;z.p=b;X(z);X(z);return R()+g*10;', [18, 29, 40, 51]),
    ('static P g[2]=' + V + ';float F(){g[0].p=7;return 2;}static P h[2]={{{1,1,1,1},F()},{{2,2,2,2},g[1].k}};',
     'return g[0].p+h[0].k+h[1].k*10+h[1].p;', [111, 111, 111, 111]),
    ('static P g[2]=' + V + ';static P h[2]=g;',
     'h[0].p=a;return h[1].p+g[0].p*10;', [16, 27, 38, 49]),
    ('static P g[2]=' + V + ';',
     'P z[2]=g;z[0].p=9;g=z;return g[0].p+g[1].p;', [15, 16, 17, 18]),
    ('static P g[2]=' + V + ';float4 F(P x[2]){return x[0].p+x[1].k;}',
     'return F(g);', [11, 12, 13, 14]),
    ('static P g[2]=' + V + ';void F(inout P x[2]){x[0].p+=1;x[1].k=x[0].k;}',
     'F(g);F(g);return g[0].p+g[1].k;', [8, 9, 10, 11]),
    ('static P g[2]=' + V + ';void F(inout P x[2]){x[1].p=x[0].p;}void G(){F(g);}float4 R(){return g[1].p;}',
     'float4 g=a;G();return R()+g*10;', [11, 22, 33, 44]),
    ('static P g[2]=' + V + ';void F(out P x[2]){x[0].p=1;x[0].k=2;x[1].p=3;x[1].k=4;}',
     'F(g);return g[0].p+g[1].k*10+g[1].p*100;', [341, 341, 341, 341]),
    ('static P g[2]=' + V + ';float4 F(P x[2]){g[0].p=0;x[1].k=1;return x[0].p;}',
     'return F(g)+g[0].p+g[1].k*10;', [101, 102, 103, 104]),
    ('static P g[2]=' + V + ';float4 E(P y[2]){return y[1].p;}float4 F(P x[2]){return E(x)+E(g);}',
     'return F(g);', [12, 14, 16, 18]),
    ('static P g[2]=' + V + ';void F(inout P x){x.p+=1;x.k=2;}',
     'F(g[1]);F(g[1]);return g[1].p+g[1].k;', [10, 11, 12, 13]),
    ('static P g[2]=' + V + ';void F(int i){g[i].p*=2;}',
     'F(0);F(1);F(1);return g[0].p+g[1].p;', [26, 32, 38, 44]),
    ('static P g[2]=' + V + ';',
     'if(a.x>0)g[0].p=b;else g[0].k=1;return g[0].p+g[0].k;', [10, 11, 12, 13]),
    ('static P g[2]=' + V + ';P F(int i){return g[i];}',
     'return F(1).p+F(0).k;', [11, 12, 13, 14]),
    ('uniform P g[2]=' + V + ';float4 F(P x){return x.p+x.k;}',
     'return F(g[1]);', [16, 17, 18, 19]),
    ('uniform Q g[2]={{{{1,2,3,4},5},{{1,2},{3,4}}},{{{6,7,8,9},10},{{5,6},{7,8}}}};',
     'return g[1].s.p+g[0].t[1].xyxy;', [9, 11, 11, 13]),
    ('struct I{int n;bool c;half2 h;};static I g[2]={{3.7,2,{1,2}},{4,0,{3,4}}};',
     'return float4(g[0].n,g[0].c,g[1].h.y,g[1].c);', [3, 1, 4, 0]),
    # Early returns: the program can be built a second time from the same source.
    ('static float c=1;float I(){c*=2;return c;}static P g[2]={{I().xxxx,2},{{3,3,3,3},4}};',
     'if(a.x<0)return a;if(a.y<0)return a*2;return c;', [2, 2, 2, 2]),
    ('static float c=1;float I(){c*=2;return c;}static P g[2]={{I().xxxx,2},{{3,3,3,3},4}};',
     'if(a.x<0)return a;if(a.y<0)return a*2;return g[0].p+g[1].k;', [6, 6, 6, 6]),
    ('static float c=1;float I(){c*=2;return c;}static P g[2]={{I().xxxx,2},{{3,3,3,3},4}};static P h[2]=g;',
     'if(a.x<0)return a;if(a.y<0)return a*2;return h[0].p+g[1].k+c;', [8, 8, 8, 8]),
    ('uniform P g[2]=' + V + ';',
     'if(a.x<0)return a;if(a.y<0)return a*2;return g[1].p+g[0].k;', [11, 12, 13, 14]),
    ('static float c=1;float I(){c*=2;return c;}static P g[2]={{I().xxxx,2},{{3,3,3,3},4}};',
     'float4 r=0;for(int i=0;i<40;i++)r=r.yzwx*.5+g[1].k;return r*0+g[0].p+c;', [4, 4, 4, 4]),
]
REFUSED = [
    'static P g[2]={{1,2,3,4,5},{6,7,8,9,10}};',
    'static P g[2]={1,2,3,4,5,6,7,8,9,10};',
    'static P g[2]={{{1,2,3,4},5}};',
]


def main():
    jobs = []
    for stage, result in (("fp", "COLOR"), ("vp", "POSITION")):
        for scope, body, want in ROWS + [(scope, "return g[1].p;", None) for scope in REFUSED]:
            if stage == "vp" and "return a*2" in body:
                continue    # an early return at run time is for fragment programs
            text = "%s%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%s}\n" % (D, scope, result, body)
            jobs.append((sys.argv[1], stage, text, [want] if want else None, body))
    return base.report("file-scope-struct-array", jobs)


if __name__ == "__main__":
    raise SystemExit(main())
