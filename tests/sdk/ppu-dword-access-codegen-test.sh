#!/usr/bin/env bash
# Codegen guard for GCC patch 0105: the compiler makes no 8-byte integer load
# or store by itself at an address it does not know to be aligned to 8 bytes.
#
# On a PS3 an ld or std at an address that is not a multiple of 8 stops the
# program when it goes to RSX local memory (RPCS3 does not model it).  Before
# 0105 a 28-byte struct of floats assigned into a vertex array was copied
# with std at offsets 28, 36 and 44, and memcpy of 8 bytes through a void
# pointer was one ld and one std.
#
# Rows compile one TU, in both data models, at -O0, -O2, -Os and -O3, and
# read the assembly:
#   - 20 functions copy, clear, fill or join data through types of 4-byte
#     alignment or through void and char pointers: none may hold an 8-byte
#     or vector load or store that does not address the stack (base r1, or
#     r31 at -O0 where it is the frame pointer);
#   - 4 controls copy a double, a struct of doubles, a struct with a 64-bit
#     member and a 64-bit integer: each must still hold its 8-byte load and
#     store through the pointer, so aligned code is unchanged;
#   - a 64-bit read from bytes at -O2 must not go through the stack at all
#     (a store followed by a wider load of the same slot is slow on a PS3);
#   - with -mdword-access=any the vertex array is filled with std again:
#     the option is the switch, and the checker sees what it must refuse.
# Skips without PS3DEV.
#
# Usage: tests/sdk/ppu-dword-access-codegen-test.sh [--ps3dev DIR]
set -u

ps3dev="${PS3DEV:-}"
[ "${1:-}" = --ps3dev ] && ps3dev="${2:-}"
if [ -z "$ps3dev" ]; then
    echo "ppu-dword-access-codegen: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "ppu-dword-access-codegen: FAIL: no PPU compiler under $ps3dev"; exit 1; }

work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
cat > "$work/t.c" <<'EOF'
/* Accesses through types of 4-byte alignment: no 8-byte access may be made. */
#include <string.h>
typedef struct { float pos[3]; float color[4]; } vertex_t;            /* 28 bytes, align 4 */
typedef struct { unsigned int w[9]; } words9_t;                       /* 36 bytes */
void store_const(vertex_t *v) { *v = (vertex_t){ { 1.0f, 2.0f, 3.0f }, { 0.25f, 0.5f, 0.75f, 1.0f } }; }
void store_array(vertex_t *v) {
    v[0] = (vertex_t){ { -1.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } };
    v[1] = (vertex_t){ {  1.0f, -1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f, 1.0f } };
    v[2] = (vertex_t){ {  0.0f,  1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f } };
}
void copy_struct(vertex_t *to, const vertex_t *from) { *to = *from; }
void copy_value(vertex_t *to, vertex_t v) { *to = v; }
vertex_t load_struct(const vertex_t *from) { return *from; }
void copy_mem(vertex_t *to, const vertex_t *from) { memcpy(to, from, sizeof *to); }
void copy_mem3(vertex_t *to, const vertex_t *from) { memcpy(to, from, 3 * sizeof *to); }
void copy_words(unsigned int *to, const unsigned int *from) { memcpy(to, from, 28); }
void clear_struct(vertex_t *v) { memset(v, 0, sizeof *v); }
void clear_words(unsigned int *w) { memset(w, 0, 36); }
void zero_init(words9_t *w) { *w = (words9_t){ { 0 } }; }
void store_members(unsigned int *w) { w[1] = 0x11111111u; w[2] = 0x22222222u; w[3] = 0x33333333u; w[4] = 0x44444444u; }
unsigned long long load_pair(const unsigned int *w) { return ((unsigned long long)w[1] << 32) | w[2]; }
/* Through pointers of unknown alignment. */
void void_copy28(void *to, const void *from) { memcpy(to, from, 28); }
void void_copy8(void *to, const void *from) { memcpy(to, from, 8); }
void void_copy16(void *to, const void *from) { memcpy(to, from, 16); }
void void_clear28(void *to) { memset(to, 0, 28); }
unsigned long long read64(const unsigned char *p) { unsigned long long v; memcpy(&v, p, 8); return v; }
void write64(unsigned char *p, unsigned long long v) { memcpy(p, &v, 8); }
unsigned long long read64_shift(const unsigned char *p) {
    return ((unsigned long long)p[0] << 56) | ((unsigned long long)p[1] << 48) | ((unsigned long long)p[2] << 40) | ((unsigned long long)p[3] << 32)
         | ((unsigned long long)p[4] << 24) | ((unsigned long long)p[5] << 16) | ((unsigned long long)p[6] << 8) | p[7];
}
/* Controls: 8-byte alignment is known, the 8-byte access must stay. */
typedef struct { double d[3]; } doubles_t;
typedef struct { unsigned long long a; unsigned int b, c; } mixed_t;
void keep_double(double *to, const double *from) { *to = *from; }
void keep_doubles(doubles_t *to, const doubles_t *from) { *to = *from; }
void keep_mixed(mixed_t *to, const mixed_t *from) { *to = *from; }
void keep_u64(unsigned long long *to, const unsigned long long *from) { *to = *from; }
void keep_clear(mixed_t *to) { memset(to, 0, sizeof *to); }
EOF

cat > "$work/scan.py" <<'EOF'
"""scan.py FILE.s MODE [-O0]: MODE word = the rule holds; MODE any = store_array holds an std again."""
import re, sys
wide = re.compile(r'^\s*(std|ld|stdu|ldu|stdx|ldx|stdux|ldux|ldbrx|stdbrx|stfd|lfd|stfdx|lfdx|lvx|stvx|lvlx|lvrx|stvlx|stvrx)\s+(.*)$')
controls = {'keep_double': ('lfd', 'stfd'), 'keep_doubles': ('ld', 'std'), 'keep_mixed': ('ld', 'std'), 'keep_u64': ('ld', 'std')}
free = {'keep_clear'}          # memset of an 8-aligned struct through a pointer: either form is right
o0 = len(sys.argv) > 3 and sys.argv[3] == '-O0'
fn, acc, stack = None, {}, {}
for line in open(sys.argv[1]):
    m = re.match(r'^\.L\.([A-Za-z_]\w*):', line)
    if m:
        fn = m.group(1); acc[fn] = []; stack[fn] = 0; continue
    if fn is None:
        continue
    if re.match(r'^\s+\.size\s', line):
        fn = None; continue
    onstack = re.search(r'\((1|2)\)\s*$', line) or (o0 and re.search(r'\(31\)\s*$', line))
    if re.search(r'\((1|31)\)\s*$', line) and re.match(r'^\s*(l|st)', line):
        stack[fn] += 1
    m = wide.match(line)
    if m and not onstack:
        acc[fn].append((m.group(1), m.group(2).strip()))
errors = []
if len(acc) != 25:
    errors.append('%d functions read, 25 expected' % len(acc))
if sys.argv[2] == 'any':
    if not any(op == 'std' for op, _ in acc.get('store_array', [])):
        errors.append('store_array: no std with -mdword-access=any')
else:
    for name, found in acc.items():
        if name in free:
            continue
        if name in controls:
            for op in controls[name]:
                if not any(o == op for o, _ in found):
                    errors.append('%s: the control lost its %s' % (name, op))
        elif found:
            errors.append('%s: %s' % (name, '; '.join('%s %s' % f for f in found)))
    if not o0 and len(sys.argv) > 3 and sys.argv[3] == '-O2':
        for name in ('read64', 'read64_shift', 'write64'):
            if stack.get(name, 1):
                errors.append('%s: %d stack accesses, 0 expected' % (name, stack.get(name, -1)))
for e in errors:
    print('    ' + e)
sys.exit(1 if errors else 0)
EOF

status=0
# The checker itself: an std through a pointer in a 4-aligned function is refused, a lost control is refused,
# and the same file without them passes.
synth() {
    for f in store_const store_array copy_struct copy_value load_struct copy_mem copy_mem3 copy_words clear_struct \
             clear_words zero_init store_members load_pair void_copy28 void_copy8 void_copy16 void_clear28 read64 \
             write64 read64_shift keep_clear; do
        printf '.L.%s:\n' "$f"; [ "$f" = "$1" ] && printf '\t%s\n' "$2"; printf '\tblr\n\t.size %s, .-.L.%s\n' "$f" "$f"
    done
    printf '.L.keep_double:\n\tlfd 0,0(4)\n\tstfd 0,0(3)\n\tblr\n\t.size keep_double, .-.L.keep_double\n'
    for f in keep_doubles keep_mixed keep_u64; do
        printf '.L.%s:\n\tld 9,0(4)\n' "$f"; [ "$f" = "$3" ] || printf '\tstd 9,0(3)\n'; printf '\tblr\n\t.size %s, .-.L.%s\n' "$f" "$f"
    done
}
refused=0
for bad in "store_const|std 9,28(3)" "copy_struct|ld 9,4(4)" "void_copy8|ldx 9,4,5" "clear_words|stdu 9,8(3)" "read64|ldbrx 3,0,3" "copy_mem|lvx 0,0,4"; do
    synth "${bad%%|*}" "${bad#*|}" none > "$work/bad.s"
    if python3 "$work/scan.py" "$work/bad.s" word -O2 >/dev/null 2>&1; then
        echo "ppu-dword-access-codegen: FAIL checker accepts '${bad#*|}' in ${bad%%|*}"; status=1
    else refused=$((refused + 1)); fi
done
synth none none keep_mixed > "$work/bad.s"
if python3 "$work/scan.py" "$work/bad.s" word -O2 >/dev/null 2>&1; then
    echo "ppu-dword-access-codegen: FAIL checker accepts a control without its std"; status=1
else refused=$((refused + 1)); fi
synth read64 "std 3,-16(1)" none > "$work/bad.s"
if python3 "$work/scan.py" "$work/bad.s" word -O2 >/dev/null 2>&1; then
    echo "ppu-dword-access-codegen: FAIL checker accepts a stack slot in read64"; status=1
else refused=$((refused + 1)); fi
synth copy_value "std 4,-16(1)" none > "$work/green.s"
if python3 "$work/scan.py" "$work/green.s" word -O2 >/dev/null 2>&1 && [ $refused -eq 8 ]; then
    echo "ppu-dword-access-codegen: ok   checker controls (8 refused, a stack access accepted)"
else
    echo "ppu-dword-access-codegen: FAIL checker controls ($refused of 8 refused)"; status=1
fi

for abi in "" -mlp64; do
    for opt in -O0 -O2 -Os -O3; do
        label="${abi:-ilp32} $opt"
        if ! out=$("$cc" $abi $opt -S "$work/t.c" -o "$work/t.s" 2>&1); then
            echo "ppu-dword-access-codegen: FAIL $label: compile"; printf '%s\n' "$out" | head -5; status=1; continue
        fi
        if res=$(python3 "$work/scan.py" "$work/t.s" word "$opt" 2>&1); then
            echo "ppu-dword-access-codegen: ok   $label"
        else
            echo "ppu-dword-access-codegen: FAIL $label"; printf '%s\n' "$res"; status=1
        fi
    done
    label="${abi:-ilp32} -O2 -mdword-access=any"
    if "$cc" $abi -O2 -mdword-access=any -S "$work/t.c" -o "$work/t.s" 2>"$work/err.txt" \
       && res=$(python3 "$work/scan.py" "$work/t.s" any -O2 2>&1); then
        echo "ppu-dword-access-codegen: ok   $label"
    else
        echo "ppu-dword-access-codegen: FAIL $label"; head -3 "$work/err.txt"; printf '%s\n' "${res:-}"; status=1
    fi
done
[ $status -eq 0 ] && echo "ppu-dword-access-codegen: PASS"
exit $status
