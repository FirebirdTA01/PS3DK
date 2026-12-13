"""Dead texture readers disappear; observable fetches and discard survive."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
from fp_sources import instructions, ucode_words


def main():
    compiler = sys.argv[1]
    here = Path(__file__).resolve().parent
    sys.path.insert(0, str(here))
    import predication_check
    with tempfile.TemporaryDirectory(dir=os.environ.get('TMPDIR')) as directory:
        root = Path(directory)
        # FIXTURES PREDICATED BY DESIGN, by exact name: their SOURCE forms a
        # predicate (a compare feeding a discard), so the compiler legitimately
        # emits a condition-code write and a non-TR condition test.  Each is
        # REQUIRED to actually be predicated (predication_check must find a
        # problem), so the list can only shrink; an unpredicated fixture in a
        # broad prefix would escape the guard (the hollow shape this audit is
        # about), which is why exact names are used and not globs.
        PREDICATED_BY_DESIGN = {'texture_kill'}
        def compile_body(name, body):
            src, out = root/(name+'.cg'), root/(name+'.bin')
            src.write_text('float4 main(float4 p:TEXCOORD0,uniform sampler2D a,uniform sampler2D b):COLOR{'+body+'}')
            run = subprocess.run([compiler,'-p','sce_fp_rsx','--emit-container',str(out),str(src)],capture_output=True,timeout=30)
            assert run.returncode == 0 and out.exists(), (name,run.returncode,run.stderr)
            # EVERY container this checker judges passes through here, so EVERY
            # read of a fragment container is guarded: routing the single loader
            # through the guard is structural - no fixture can bypass it.
            # PREDICATION, read from the CONTAINER FIELDS: a container whose
            # colour write carried NVFX_COND_FL - a write that never executes -
            # decodes to the same text as an unconditional one, and every row
            # below would still pass on it.  predication_check.py reads the
            # condition test (hw[1] bits 18..20), the condition-code write
            # (hw[0] bit 8) and the OUT_NONE shape; mutate() flips the first
            # R0 write to NVFX_COND_FL and the rejection must name THAT
            # instruction for THAT reason, so a rejection for an unrelated
            # field does not satisfy the control.
            blob = out.read_bytes()
            if name in PREDICATED_BY_DESIGN:
                found = predication_check.problems(blob)
                # The check's OWN marker, keyed by digest: this container is
                # required to be predicated, so it is not a mutation target
                # (mutation-sweep classifies it by-design, never as an escape).
                predication_check.log_by_design(blob)
                assert found, (name, 'excluded as predicated-by-design but predication_check says it is clean - the exclusion list is stale')
                # The mutation must be rejected FOR THE MUTATION'S OWN REASON,
                # exactly as predication_check --control does for every other
                # row: flipping the first R0 write's condition test to NVFX_COND_FL
                # must make the predicate name THAT instruction for THAT reason.
                # A bare "found something" assertion cannot tell a real guard from
                # one that fires on any problem, which is the hollow shape this
                # audit is about.
                mutant, index = predication_check.mutate(blob)
                expected = "instruction %d has condition test 0 (not TR): a predicated write" % index
                found_mutant = predication_check.problems(mutant)
                assert expected in found_mutant, (
                    name, 'the COND_FL mutation was not rejected for its own reason: %r'
                    % (found_mutant,))
            else:
                predication_check.check_container_and_control(blob, name, lambda msg: (_ for _ in ()).throw(AssertionError(msg)))
            words = ucode_words(blob)
            assert words, (name,'empty program')
            return words
        cases = [
            ('unused','float4 dead=tex2D(b,p.xy);return tex2D(a,p.xy);','return tex2D(a,p.xy);'),
            ('overwritten','float4 c=tex2D(b,p.xy)*2;c=tex2D(a,p.xy);return c;','return tex2D(a,p.xy);'),
            ('projective','float4 dead=tex2Dproj(b,p);return tex2D(a,p.xy);','return tex2D(a,p.xy);'),
            ('transitive','float4 dead=tex2D(b,tex2D(a,p.xy).xy);return p;','return p;'),
        ]
        for name, body, twin in cases:
            assert compile_body(name,body) == compile_body(name+'_twin',twin), (name,'dead fetch differs from live twin')
        for name, body, count, kill in [
            ('two_live','return tex2D(a,p.xy)+tex2D(b,p.zw);',2,False),
            ('texture_kill','if(tex2D(b,p.xy).x<0.5)discard;return tex2D(a,p.xy);',2,True),
            ('alpha_kill','\n#pragma alphakill b\nfloat4 dead=tex2D(b,p.xy);return tex2D(a,p.xy);',2,False),
            ('upper_alpha_kill','\n#pragma ALPHAKILL b\nfloat4 dead=tex2D(b,p.xy);return tex2D(a,p.xy);',2,False),
        ]:
            ops = [(w[0]>>24)&63 for w,_ in instructions(compile_body(name,body))]
            assert ops.count(0x17) == count, (name,'live fetch lost',ops)
            if kill: assert 0x12 in ops, (name,'discard lost',ops)
    predication_check.require_control_ran('dead-texture', lambda msg: (_ for _ in ()).throw(AssertionError(msg)))
    print('dead-texture: PASS (dead chains match twins; live fetches and discard retained)')


if __name__ == '__main__':
    main()
