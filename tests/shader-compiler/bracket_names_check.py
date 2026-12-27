"""Bracketed semantic names: TEXUNIT[2] recorded as TEXUNIT[2], C[010] as C[8]."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def require(condition, message):
    if not condition:
        raise ValueError(message)


def main(compiler):
    cases = [
        ('TEXUNIT2', 'uniform sampler2D s:TEXUNIT2;float4 main(float4 p:TEXCOORD0):COLOR{return tex2D(s,p.xy);}', 'TEXUNIT2'),
        ('TEXUNIT_bracket', 'uniform sampler2D s:TEXUNIT[2];float4 main(float4 p:TEXCOORD0):COLOR{return tex2D(s,p.xy);}', 'TEXUNIT[2]'),
        ('C2', 'uniform sampler2D s:C2;float4 main(float4 p:TEXCOORD0):COLOR{return tex2D(s,p.xy);}', 'C2'),
        ('C_bracket', 'uniform sampler2D s:C[2];float4 main(float4 p:TEXCOORD0):COLOR{return tex2D(s,p.xy);}', 'C[2]'),
        ('C009', 'uniform sampler2D s:C009;float4 main(float4 p:TEXCOORD0):COLOR{return tex2D(s,p.xy);}', 'C009'),
        ('C_bracket_leading', 'uniform sampler2D s:C[010];float4 main(float4 p:TEXCOORD0):COLOR{return tex2D(s,p.xy);}', 'C[8]'),
    ]
    with tempfile.TemporaryDirectory(prefix='ps3dk-bracket-names-') as temp:
        work = Path(temp)
        for i, (name, text, expected_semantic) in enumerate(cases):
            src, dst = work/f'{i}.cg', work/f'{i}.bin'
            src.write_text(text)
            p = subprocess.run([compiler,'-p','sce_fp_rsx','--emit-container',str(dst),str(src)],capture_output=True,timeout=20)
            require(p.returncode == 0 and dst.exists(), name+': compile failed: '+p.stderr.decode(errors='replace'))
            blob = dst.read_bytes()
            count, offset = struct.unpack_from('>2I', blob, 12)
            found = False
            for j in range(count):
                r = struct.unpack_from('>12I', blob, offset + 48*j)
                if r[0] != 1066:  # not a 2D sampler
                    continue
                sem_offset = r[4]
                if sem_offset == 0:
                    continue
                semantic = blob[sem_offset:].split(b'\0', 1)[0].decode()
                if semantic == expected_semantic:
                    found = True
                    break
            require(found, name+': expected semantic '+expected_semantic+' not found')
            print('PASS:', name)
    print('PASS: bracketed semantic names')


if __name__ == '__main__':
    try:
        main(sys.argv[1])
    except (ValueError, OSError, subprocess.TimeoutExpired) as error:
        print('FAIL:',error,file=sys.stderr)
        sys.exit(1)