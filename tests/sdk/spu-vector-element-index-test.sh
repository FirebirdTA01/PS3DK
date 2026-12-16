#!/usr/bin/env bash
# Stores to vector elements with a computed index compile.  The loop gives the
# compiler indexes out of range in code that never runs.
#
# usage: spu-vector-element-index-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-vector-element-index: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
bad=0
for type in "unsigned int" "unsigned short" "unsigned char"; do
    for opt in -O0 -O2 -O3; do
        out=$("$ps3dev/spu/bin/spu-elf-gcc" -x c $opt -S -o /dev/null - 2>&1 <<SOURCE
typedef $type vector_type __attribute__((vector_size(16)));
extern void use(vector_type);
static inline vector_type gather(unsigned size, unsigned components)
{
    vector_type order = { 0 };
    for (unsigned c = 0; c < components; ++c)
        for (unsigned i = 0; i < size; ++i) {
            const unsigned to = c * size + i, shift = 24 - 8 * (to & 3);
            order[to >> 2] = (order[to >> 2] & ~(255u << shift)) | (c * 4 + 4 - size + i) << shift;
        }
    return order;
}
void one(unsigned n) { use(gather(1, n)); }
void two(unsigned n) { use(gather(2, n)); }
SOURCE
        ) || { echo "spu-vector-element-index: FAIL $type $opt: $(printf '%s' "$out" | grep -m1 error)"; bad=1; }
    done
done
[ $bad = 0 ] && echo "spu-vector-element-index: PASS"
exit $bad
