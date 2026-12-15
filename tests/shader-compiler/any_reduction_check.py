"""any() reduces nonzero scalar/vector lanes; it evaluates its argument once.

Reference475: widths 1..4, float/half/int/bool, FP/VP, zero and signed live
lanes all equal the explicit reduction on the established compiler. Bool operands use
direct OR (the established compiler rejects bool != 0). Our twins compare entire
containers. Source-defined any remains a source call.
Scalar all() (reported C1101 "ambiguous"): reference475 accepts all() and any()
on a scalar float/half/int/bool and on float/int/bool literals in both
profiles, and every scalar all(x) is byte-identical to any(x) and to the
nonzero twin there; the scalar rows below pin that. The VP half/int
conversion gaps refuse all() exactly as they refuse any().
The spatial rig pair is strict on ours; the established compiler emits different legal
instruction sequences for those spellings. Both match on pixels, with two
output levels in R/B and a last-lane mutant differing on half the image.
Implementation mutants: skip last lane, AND for OR, evaluate the argument twice.
"""
import itertools
from pathlib import Path
import subprocess
import sys
import tempfile

from fp_vecmatmul_check import require
from uniform_container_check import check_container
from uniform_container_check import Container
from fp_sources import instructions, ucode_words
from vp_pow_vector_check import evaluate


def program(profile, setup, expression, prefix='', output='float4(r,0,0,1)'):
    body=setup+'float r='+expression+';'
    if profile == 'sce_fp_rsx':
        return prefix+'float4 main(float4 t:TEXCOORD0):COLOR{'+body+'return '+output+';}\n'
    return (prefix+'void main(float4 p:POSITION,float4 t:TEXCOORD0,'
            'out float4 pos:POSITION,out float4 c:TEXCOORD0){pos=p;'+body+'c='+output+';}\n')


def cases():
    for profile in ('sce_fp_rsx','sce_vp_rsx'):
        for base in ('float','half','int','bool'):
            for width in range(1,5):
                lanes='xyzw'[:width]
                typ=base+(str(width) if width>1 else '')
                setup=f'{typ} v={typ}(t.{lanes});'
                if profile=='sce_fp_rsx' and base=='bool':
                    numeric='float'+(str(width) if width>1 else '')
                    setup=f'{typ} v=t.{lanes}!={numeric}(0);'
                values=['v.'+lane for lane in lanes] if width>1 else ['v']
                twin=' || '.join(values if base=='bool' else [v+' != 0' for v in values])
                a,b=program(profile,setup,'any(v)'),program(profile,setup,twin)
                if profile=='sce_vp_rsx' and base!='float':
                    # Native inputs exercise reduction independently of the
                    # inherited VP half/float-to-int conversion gaps below.
                    a=a.replace('float4 t:',base+'4 t:')
                    b=b.replace('float4 t:',base+'4 t:')
                yield profile,typ,a,b
                if width==1:
                    # Scalar all() is the same reduction as scalar any().
                    yield profile,'all-'+typ,a.replace('any(v)','all(v)'),b
        for name,values in [('zero','0.0,-0.0,0.0,-0.0'),('negative','0.0,0.0,0.0,-2.0'),('positive','0.0,3.0,0.0,0.0')]:
            setup='float4 v=float4('+values+');'
            yield profile,name,program(profile,setup,'any(v)'),program(profile,setup,'v.x!=0 || v.y!=0 || v.z!=0 || v.w!=0')
        # constant-any-fold: the established compiler folds this literal reduction; ours still emits
        # an exact runtime reduction. Pin it against our explicit form.
        setup='float2 v=float2(-1.0,0.0);'
        yield profile,'negative-literal-lane',program(profile,setup,'any(v)'),program(profile,setup,'v.x!=0 || v.y!=0')
        # Bool constants have normalized payloads (0/1). Changing !=0 to >0
        # is equivalent for them; replacing this lane with false is not.
        setup='bool2 v=bool2(true,false);'
        yield profile,'bool-constant-lane',program(profile,setup,'any(v)'),program(profile,setup,'v.x || v.y')
        # (t_dff44c8e) the reported failure was all(float x) / all(bool b) on a
        # SCALAR argument, which C1101 refused as "ambiguous".  The vector
        # overload (above) is unchanged; these two scalar overloads are the fix.
        # all(t.x) is the same value as the nonzero comparison twin and is
        # byte-identical to it on the FP path (both lower to CmpNe).
        # all(v) on an already-normalized bool is the identity, hence byte-
        # identical to (v).  Both are pinned by the strict byte-twin rule that
        # this file already applies to every other row.
        yield profile,'scalar-all-float',program(profile,'','all(t.x)'),program(profile,'','t.x != 0')
        setup='bool v = t.x != 0;'
        yield profile,'scalar-all-bool',program(profile,setup,'all(v)'),program(profile,setup,'v')
        # Literal arguments: the established compiler folds all(2.0) and any(2.0) to the
        # same constant as true; ours emits a runtime reduction for the float
        # literal (constant-any-fold above), so pin all == any and the bool
        # literal against its value.
        yield profile,'scalar-all-literal',program(profile,'','all(2.0)'),program(profile,'','any(2.0)')
        yield profile,'scalar-all-true',program(profile,'','all(true)'),program(profile,'','true')
        prefix='float any(float x){return x+2.0;}\n'
        yield profile,'source-any',program(profile,'','any(t.x)',prefix),program(profile,'','t.x+2.0',prefix)
        # Observe t after the call, so a repeated argument evaluation changes
        # the returned value even when the reduction remains true.
        output='float4(r,t.x,t.y,1)'
        yield profile,'single-evaluation',program(profile,'','any(t++)',output=output),program(profile,'float4 v=t++;','v.x!=0 || v.y!=0 || v.z!=0 || v.w!=0',output=output)


def compile_one(compiler, root, name, source, profile, refuse=False, diagnostic=None):
    src=root/(name+'.cg'); dst=root/(name+'.bin')
    src.write_text(source)
    require(not dst.exists(),name+': output exists before compilation')
    p=subprocess.run([compiler,'-p',profile,'--emit-container',str(dst),str(src)],cwd=root,capture_output=True,text=True,timeout=60)
    if refuse:
        require(p.returncode==1 and not dst.exists(),name+': expected exit1/no container: '+p.stderr)
        require(diagnostic in p.stderr if diagnostic else "no matching function for call to 'any(" in p.stderr,name+': wrong refusal: '+p.stderr)
        return None
    require(p.returncode==0,name+f': expected acceptance, got {p.returncode}: '+p.stderr)
    require(dst.is_file() and dst.stat().st_size>0,name+': no container')
    blob=dst.read_bytes()
    require(not check_container(blob)['issues'],name+': invalid container')
    return blob


def main(compiler):
    compiler=str(Path(compiler).resolve())
    scratch=Path(__file__).resolve().parents[2]/'.local/tmp'
    scratch.mkdir(parents=True,exist_ok=True)
    twins=refusals=values=0
    with tempfile.TemporaryDirectory(prefix='any-reduction-',dir=scratch) as temp:
        root=Path(temp)
        for profile,label,source,twin in cases():
            name=profile+'-'+label
            a=compile_one(compiler,root,name,source,profile)
            b=compile_one(compiler,root,name+'-twin',twin,profile)
            require(a==b,name+': explicit reduction twin differs')
            if label=='single-evaluation':
                count=lambda blob: len(list(instructions(ucode_words(blob)))) if profile=='sce_fp_rsx' else Container(blob).ucode_size//16
                require(count(a)==count(b)>0,name+': single-evaluation instruction count differs')
                print(f'{name}: {count(a)} instructions, same as once-evaluated twin')
            twins+=1
        fixtures=Path(__file__).resolve().parents[2]/'tools/rsx-cg-compiler/tests/shaders'
        a=compile_one(compiler,root,'spatial-any',(fixtures/'fp_any_reduction_f.cg').read_text(),'sce_fp_rsx')
        b=compile_one(compiler,root,'spatial-twin',(fixtures/'fp_any_reduction_twin_f.cg').read_text(),'sce_fp_rsx')
        require(a==b,'spatial-any: explicit reduction twin differs')
        twins+=1
        # numeric-bool-conversion: the constructor now compares against zero. Retain the
        # independent truncation spelling as a near-miss control.
        setup='bool b=bool(t.x);'
        gap=compile_one(compiler,root,'bool-cast-gap',program('sce_fp_rsx',setup,'any(b)'),'sce_fp_rsx')
        wrong=compile_one(compiler,root,'bool-cast-gap-int',program('sce_fp_rsx',setup,'int(t.x)'),'sce_fp_rsx')
        correct=compile_one(compiler,root,'bool-cast-gap-correct',program('sce_fp_rsx',setup,'t.x!=0'),'sce_fp_rsx')
        require(gap==correct and gap!=wrong,'numeric-bool-conversion: bool cast must match nonzero and differ from truncation')
        for profile in ('sce_fp_rsx','sce_vp_rsx'):
            for label,expr in [('no-args','any()'),('two-args','any(t.x,t.y)')]:
                compile_one(compiler,root,profile+'-'+label,program(profile,'',expr),profile,refuse=True)
                refusals+=1
        for width in range(1,5):
            typ='bool'+(str(width) if width>1 else '')
            numeric='float'+(str(width) if width>1 else '')
            arg='t.'+'xyzw'[:width]
            a=compile_one(compiler,root,'vp-bool-conversion-'+typ,
                          program('sce_vp_rsx',f'{typ} v={typ}({arg});','any(v)'), 'sce_vp_rsx')
            b=compile_one(compiler,root,'vp-bool-conversion-'+typ+'-twin',
                          program('sce_vp_rsx',f'{typ} v={arg}!={numeric}(0);','any(v)'), 'sce_vp_rsx')
            require(a==b,'VP bool conversion: explicit comparison twin differs')
            twins+=1
        for base in ('half','int'):
            for width in range(1,5):
                typ=base+(str(width) if width>1 else '')
                setup=f'{typ} v={typ}(t.'+'xyzw'[:width]+');'
                if base=='int':
                    # By value: the cut towards zero comes first, so 0.5 and -0.5 are zero.
                    for function in ('any','all'):
                        blob=compile_one(compiler,root,'vp-int-'+function+'-'+typ,
                                         program('sce_vp_rsx',setup,function+'(v)'), 'sce_vp_rsx')
                        for lanes in itertools.product((-1.5,-.5,0.,1.),repeat=width):
                            t=list(lanes)+[3.]*(4-width)
                            got=evaluate(blob,{},inputs={0:[1.]*4,8:t},binary32=True,predication=True).get(7)
                            want=[float({'any':any,'all':all}[function](abs(x)>=1 for x in lanes)),0.,0.,1.]
                            require(got==want,f'vp-int-{function}-{typ}: t={t} gave {got}, want {want}')
                            values+=1
                    continue
                diagnostic='half precision is fragment-only'
                compile_one(compiler,root,'vp-conversion-gap-'+typ,
                            program('sce_vp_rsx',setup,'any(v)'), 'sce_vp_rsx',
                            refuse=True,diagnostic=diagnostic)
                refusals+=1
                if width==1:
                    # Same inherited gap through scalar all() (the established compiler accepts).
                    compile_one(compiler,root,'vp-conversion-gap-all-'+typ,
                                program('sce_vp_rsx',setup,'all(v)'), 'sce_vp_rsx',
                                refuse=True,diagnostic=diagnostic)
                    refusals+=1
    require((twins,refusals,values)==(67,9,680),f'incomplete table: {twins}/{refusals}/{values}')
    print(f'any-reduction: PASS ({twins} strict twins incl. 16 scalar all(), 4 arity refusals, 5 inherited VP half gaps, {values} VP int values, bool-cast nonzero control)')


if __name__=='__main__':
    try:
        main(sys.argv[1])
    except (AssertionError,subprocess.TimeoutExpired) as error:
        sys.exit('FAIL: '+str(error))
