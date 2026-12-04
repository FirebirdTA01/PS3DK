"""Generate the calls included by gcm-debug-coverage-host.c: one call per
header command writer, for the exactly-once hook coverage test
(gcm-debug-coverage-test.sh).

Writers are the static inline functions of gcm_state_native.h,
gcm_tex_bridge.h and gcm_cg_bridge.h that take a CellGcmContextData *
first.  Arguments are synthesised from the parameter types; a writer with
a parameter we cannot synthesise is listed as skipped (the test prints the
list, and the shell script pins its length so a new skip is noticed).

usage: gcm-debug-coverage-gen.py ROOT OUT_INC"""
import re
import sys

root, out = sys.argv[1], sys.argv[2]
headers = ['sdk/include/cell/gcm/gcm_state_native.h',
           'sdk/include/cell/gcm/gcm_tex_bridge.h',
           'sdk/include/cell/gcm/gcm_cg_bridge.h',
           'sdk/include/cell/gcm/gcm_command_c.h']   # the public cellGcm* layer, incl. forwarders to the legacy emitters

sig_re = re.compile(r'static inline\s+void\s+(\w+)\s*\(([^)]*)\)\s*\{', re.S)

INT_TYPES = {'uint8_t', 'uint16_t', 'uint32_t', 'int32_t', 'int16_t', 'int8_t', 'u8', 'u16', 'u32',
             's32', 's16', 'unsigned', 'int', 'uint64_t', 'u64', 'bool', 'size_t'}
FLOAT_TYPES = {'float', 'f32', 'double'}
NL = chr(10)


def arg_for(ptype, pname, large=False):
    t = ' '.join(ptype.replace('const ', '').split())
    if t in INT_TYPES:
        low = pname.lower()
        if pname == 'method':
            return '0x1818'   # a real 3D method (VERTEX_DATA); offsets are 4-aligned
        if pname in ('offset', 'jump_offset', 'call_offset'):
            return '0x1000'   # jump/call targets and offsets are 4-aligned
        if pname == 'size':
            return '4'        # components per attribute: at most 4 in both profiles
        if 'count' in low or pname in ('n', 'sizeInWords', 'words'):
            return '40' if large else '4'   # large: several batches / packets
        if pname in ('width', 'height', 'w', 'h', 'rowCount', 'bytesPerRow'):
            return '40' if large else '4'
        if pname == 'bytesPerPixel':
            return '4'
        if 'pitch' in low:
            return '70000' if large else '16'   # large: outside the 16-bit pitch range
        return '1'
    if t in FLOAT_TYPES:
        return '1.0f'
    base = t.replace('*', '').strip()
    if t.endswith('*') and t.count('*') == 1 and base in INT_TYPES | FLOAT_TYPES | {'void', 'char'}:
        return '(void *)g_scratch'
    if t.replace(' ', '') == 'void**':
        return '&g_ptr'
    if base in ('CellGcmTexture', 'gcmTexture') and t.count('*') == 1:
        return '(void *)&g_tex'
    if base == 'CellCgbVertexProgramConfiguration' and t.count('*') == 1:
        return '&g_vpconf'
    if base == 'CellCgbFragmentProgramConfiguration' and t.count('*') == 1:
        return '&g_fpconf'
    if t.count('*') == 1 and re.match(r'^(struct\s+)?\w+\s*\*$', t):
        return '(void *)g_blob'   # any other struct: a zeroed, aligned blob
    return None


writers, skipped, forwarders, seen = [], [], [], set()
for h in headers:
    text = open('%s/%s' % (root, h), encoding='utf-8').read()
    for m in sig_re.finditer(text):
        name, params = m.group(1), m.group(2)
        if name in seen:
            continue
        ps = [p.strip() for p in params.split(',') if p.strip()]
        body_end0 = text.find(NL + '}' + NL, m.end())
        body0 = text[m.end():body_end0 if body_end0 > 0 else len(text)]
        has_ctx = bool(ps) and bool(re.match(r'(const\s+)?(CellGcmContextData|gcmContextData)\s*\*', ps[0]))
        global_ctx = (not has_ctx) and name.startswith('cellGcm') and 'gCellGcmCurrentContext' in body0
        if not has_ctx and not global_ctx:
            continue
        seen.add(name)
        body_end = text.find(NL + '}' + NL, m.end())
        body = text[m.end():body_end if body_end > 0 else len(text)]
        ok = True
        profiles = []
        for large in (False, True):
            args = ['&ctx'] if has_ctx else []
            for p in (ps[1:] if has_ctx else ps):
                pm = re.match(r'(.*?)(\w+)(\s*\[[^\]]*\])?$', p)
                ptype, pname, arr = pm.group(1), pm.group(2), pm.group(3)
                if arr:
                    ptype += '*'
                a = arg_for(ptype.strip(), pname, large)
                if a is None:
                    ok = False
                    break
                args.append(a)
            profiles.append(', '.join(args))
        if ok:
            writers.append((name, profiles[0]))
            if profiles[1] != profiles[0]:
                writers.append((name, profiles[1]))
        else:
            skipped.append(name)

# The rsx-legacy emitters, called directly: every
#   void RSX_FUNC(Name)(gcmContextData *context, ...);
# in rsx/commands_inc.h, as rsxName and rsxNameUnsafe.
legacy_re = re.compile(r'^void RSX_FUNC\((\w+)\)\(gcmContextData \*context\s*,?([^)]*)\);', re.M)
inc = open('%s/sdk/include/rsx/commands_inc.h' % root, encoding='utf-8').read()
for m in legacy_re.finditer(inc):
    base, params = m.group(1), m.group(2)
    ps = [p.strip() for p in params.split(',') if p.strip()]
    for suffix in ('', 'Unsafe'):
        name = 'rsx%s%s' % (base, suffix)
        if name in seen:
            continue
        seen.add(name)
        ok = True
        profiles = []
        for large in (False, True):
            args = ['(gcmContextData *)&ctx']
            for p in ps:
                pm = re.match(r'(.*?)(\w+)(\s*\[[^\]]*\])?$', p)
                ptype, pname, arr = pm.group(1), pm.group(2), pm.group(3)
                if arr:
                    ptype += '*'
                a = arg_for(ptype.strip(), pname, large)
                if a is None:
                    ok = False
                    break
                args.append(a)
            profiles.append(', '.join(args))
        if ok:
            writers.append((name, profiles[0]))
            if profiles[1] != profiles[0]:
                writers.append((name, profiles[1]))
        else:
            skipped.append(name)

lines = ['/* Generated by gcm-debug-coverage-gen.py - do not edit. */',
         'static void run_all(void)', '{']
for name, args in writers:
    lines.append('    ring_reset(); %s(%s); ring_judge("%s");' % (name, args, name))
lines += ['}', '', 'static const char *const skipped[] = {']
lines += ['    "%s",' % name for name in skipped]
lines += ['    0', '};', 'static const char *const forwarders[] = {']
lines += ['    "%s",' % name for name in forwarders]
lines += ['    0', '};', '#define N_SKIPPED %d' % len(skipped), '#define N_WRITERS %d' % len(writers), '']
open(out, 'w', encoding='utf-8', newline='').write(NL.join(lines))
print('writers %d, skipped %d, library forwarders %d' % (len(writers), len(skipped), len(forwarders)))
