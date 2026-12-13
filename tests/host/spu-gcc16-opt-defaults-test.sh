#!/usr/bin/env bash
# The SPU GCC 16 port turns loop-pattern distribution off at every level (it turns
# copy and clear loops into memcpy/memset calls; much SPU code links without a
# C library, and at -O3 the loops measured faster).  The default must hold for
# optimize attributes and pragmas too, which recompute the -O defaults; so it lives in the target
# optimization table, not in spu_option_override, which those never rerun.
# late-combine runs at its GCC 16 default: patch 0040 makes every SPU address
# mode dependent, which is what kept the pass from narrowing a reloaded MEM.
#
# Static mode (default, runs in CI): the series sets loop distribution in
# spu_option_optimization_table, leaves late-combine alone, defines the
# mode-dependent address hook, and no patch forces either pass in
# spu_option_override.
#
# Compiler mode (SPU16_GCC=<path to a GCC 16 spu-elf-gcc>): compile a copy
# loop and check for a memset call, and check which files run late-combine,
# at -O2, -Os, -O3, under optimize attributes and pragmas, and with explicit
# -f options (which must still win).
set -uo pipefail
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
series="$repo_root/patches/spu/gcc-16.x"
fail=0
ok()  { printf 'spu-gcc16-opt-defaults: ok   %s\n' "$*"; }
bad() { printf 'spu-gcc16-opt-defaults: FAIL %s\n' "$*"; fail=1; }

# A failed search is not evidence that an option or dump is absent.
match() { # <yes|no> <pattern> <text> <label>
    local want=$1 pattern=$2 text=$3 label=$4 rc=0 got=no
    grep -q -- "$pattern" <<<"$text" || rc=$?
    case $rc in
        0) got=yes ;;
        1) ;;
        *) bad "$label: grep failed ($rc)"; return ;;
    esac
    [[ "$got" == "$want" ]] && ok "$label" || bad "$label: match $got, want $want"
}

# Lines the series adds, by file.
added() { # <file path in the gcc tree>
    awk -v f="$1" '/^diff --git /{on = ($3 == "a/" f)} on && /^\+[^+]/' "$series"/[0-9]*.patch | tr -d '\r'
}
common=$(added gcc/common/config/spu/spu-common.cc) || { bad "reading spu-common.cc patch lines failed"; exit 1; }
match yes 'OPT_ftree_loop_distribute_patterns' "$common" "spu-common.cc sets OPT_ftree_loop_distribute_patterns in the optimization table"
match no 'OPT_LEVELS_3_PLUS, OPT_ftree_loop_distribute_patterns' "$common" "loop-pattern distribution stays off at -O3 too"
match no 'OPT_flate_combine_instructions' "$common" "spu-common.cc leaves late-combine at the GCC default"
match yes 'define TARGET_OPTION_OPTIMIZATION_TABLE spu_option_optimization_table' "$common" "TARGET_OPTION_OPTIMIZATION_TABLE is the SPU table"
spu=$(added gcc/config/spu/spu.cc) || { bad "reading spu.cc patch lines failed"; exit 1; }
match yes 'define TARGET_MODE_DEPENDENT_ADDRESS_P spu_mode_dependent_address_p' "$spu" "TARGET_MODE_DEPENDENT_ADDRESS_P is the SPU hook"
match yes 'opt_for_fn (current_function_decl, optimize_size))' "$spu" "-Os padding follows the function's own -Os (not cold-at-O2)"
match yes 'if (!OPTION_SET_P (spu_dual_nops)' "$spu" "an explicit -mdual-nops still wins at -Os"
match no 'optimize_function_for_size_p' "$spu" "-O2 cold functions keep their padding"
# 0042: the quadword access keeps the scalar access's object.
keep=$(grep -c -- 'spu_keep_object (change_address' <<<"$spu") || true
[[ "$keep" == 4 ]] && ok "four quadword loads/stores keep the object" || bad "spu_keep_object (change_address ...) count $keep, want 4"
match yes 'spu_keep_object_rmw (lmem, ops\[0\]);' "$spu" "the read-modify-write re-read keeps the object (not through restrict)"
match yes 'spu_keep_object_rmw (smem, ops\[0\]);' "$spu" "the read-modify-write store keeps the object (not through restrict)"
match yes 'SSA_NAME_PTR_INFO (ptr)->pt.vars_contains_restrict' "$spu" "restrict-derived pointers keep no object on read-modify-write"
match yes 'base = build2 (MEM_REF, char_type_node, ptr,' "$spu" "one object tree per pointer (PRE and CSE still merge)"
match yes 'clear_mem_offset (qmem);' "$spu" "the kept object has an unknown offset"
match yes 'clear_mem_size (qmem);' "$spu" "the kept object has an unknown size"
match yes 'OPT_Wsub_quadword_align' "$spu" "a static variable aligned below 16 warns"
match yes '&& !TREE_READONLY (decl) && !DECL_ARTIFICIAL (decl)' "$spu" "read-only and compiler-made objects are not reported"
match yes '&& !spu_linker_list_section_p (decl))' "$spu" "only linker-collected pointer-list sections are exempt"
match no 'lookup_attribute ("section", DECL_ATTRIBUTES (decl)))' "$spu" "a user section does not silence the warning"
# 0043: base + index addresses whose two parts are misaligned cost an add.
match yes 'return base_align < 16 && index_align < 16 ? 1 : 0;' "$spu" "a sub-quadword access with both parts misaligned costs one add"
match yes 'define TARGET_ADDRESS_MISALIGN_COST spu_address_misalign_cost' "$spu" "the SPU defines the misalign-cost hook"
ivo=$(added gcc/tree-ssa-loop-ivopts.cc) || { bad "reading tree-ssa-loop-ivopts.cc patch lines failed"; exit 1; }
match yes 'targetm.address_misalign_cost (mem_mode, base_align,' "$ivo" "get_address_cost asks the hook"
match yes 'if (two_part_p && (exact_niter_p || !(max_niter >= 0 && max_niter < 8)))' "$ivo" "no charge in a loop likely to run at most 8 times, unless its trip count is a constant"
match yes '&& optimize_loop_for_speed_p (data->current_loop));' "$ivo" "the constant-trip exception is for speed only (-Os unchanged)"
# 0044: a branch on a byte compare is done on the extended word.
match yes '&& GET_MODE (op0) == QImode' "$spu" "a QImode branch compare is widened"
match yes '&& CONST_INT_P (op1)' "$spu" "only a compare against a constant is widened"
match yes '&& op1 != const0_rtx)' "$spu" "a byte test against zero is left alone"
opt=$(added gcc/config/spu/spu.opt) || { bad "reading spu.opt patch lines failed"; exit 1; }
match yes 'Target Warning Var(warn_sub_quadword_align) Init(1)' "$opt" "-Wsub-quadword-align is on by default"
# The hook body: exactly "return true;" between its signature and the closing brace.
body=$(awk '{sub(/\r$/, "")} /^\+spu_mode_dependent_address_p \(/{on=1} on && /^\+  return true;$/ {n++} on && /^\+}/{exit} END {print n+0}' "$series"/[0-9]*.patch) \
    || { bad "reading hook body failed"; exit 1; }
[[ "$body" == 1 ]] && ok "spu_mode_dependent_address_p returns true" || bad "spu_mode_dependent_address_p does not return true"
# Net effect on spu.cc: added minus removed assignments of the two flags.
net=$(awk '/^diff --git /{on = ($3 == "a/gcc/config/spu/spu.cc")}
           on && /^[+-][^+-].*flag_(late_combine_instructions|tree_loop_distribute_patterns) *=/ {n += (substr($0,1,1) == "+") ? 1 : -1}
           END {print n + 0}' "$series"/[0-9]*.patch) || { bad "reading flag assignments failed"; exit 1; }
[[ "$net" == 0 ]] && ok "spu.cc does not assign either flag" || bad "spu.cc still assigns the flags ($net net)"

for definition in TARGET_MODE_DEPENDENT_ADDRESS_P TARGET_OPTION_OPTIMIZATION_TABLE; do
    net=$(awk -v name="$definition" '
        /^diff --git / {on = ($3 == "a/gcc/config/spu/spu.cc" || $3 == "a/gcc/common/config/spu/spu-common.cc")}
        on && ($1 == "+#define" || $1 == "-#define") && $2 == name {n += ($1 == "+#define") ? 1 : -1}
        END {print n+0}' "$series"/[0-9]*.patch) || { bad "reading $definition definitions failed"; exit 1; }
    [[ "$net" == 1 ]] && ok "$definition is net-defined" || bad "$definition net define count $net, want 1"
done

if [[ -n "${SPU16_GCC:-}" ]]; then
    cc=$SPU16_GCC
    version=$("$cc" -dumpversion) || { bad "SPU16_GCC version query failed"; exit 1; }
    [[ "$version" == 16.* ]] || { bad "SPU16_GCC is not GCC 16: $version"; exit 1; }
    work=$(mktemp -d "${TMPDIR:-/tmp}/spu-opt-defaults.XXXXXX") || exit 1
    trap 'rm -rf "$work"' EXIT
    loop='(char *d, int n) { for (int i = 0; i < n; i++) d[i] = 0; }'
    printf 'void f%s\n' "$loop" > "$work/plain.c"
    printf '__attribute__((optimize("O2"))) void f%s\n' "$loop" > "$work/attr-O2.c"
    printf '__attribute__((optimize("Os"))) void f%s\n' "$loop" > "$work/attr-Os.c"
    printf '#pragma GCC optimize ("O2")\nvoid f%s\n' "$loop" > "$work/pragma-O2.c"
    printf '__attribute__((optimize("tree-loop-distribute-patterns"))) void f%s\n' "$loop" > "$work/attr-ldp.c"
    printf '#pragma GCC optimize ("tree-loop-distribute-patterns")\nvoid f%s\n' "$loop" > "$work/pragma-ldp.c"
    printf '#pragma GCC optimize ("no-tree-loop-distribute-patterns")\nvoid f%s\n' "$loop" > "$work/pragma-noldp.c"
    printf '__attribute__((optimize("no-late-combine-instructions"))) void f%s\n' "$loop" > "$work/attr-nolc.c"
    memset() { # <want yes|no> <file> <options...>
        local want=$1 f=$2; shift 2
        if ! "$cc" "$@" -S -o "$work/out.s" "$work/$f" 2>"$work/err"; then bad "$f $*: compile failed: $(head -1 "$work/err")"; return; fi
        local got=no rc=0
        grep -q 'memset' "$work/out.s" || rc=$?
        case $rc in 0) got=yes;; 1) ;; *) bad "$f $*: assembly search failed ($rc)"; return;; esac
        [[ "$got" == "$want" ]] && ok "$f $*: memset $got" || bad "$f $*: memset $got, want $want"
    }
    memset no  plain.c     -O2
    memset no  plain.c     -Os
    memset no  plain.c     -O3
    memset yes plain.c     -O2 -ftree-loop-distribute-patterns
    memset no  plain.c     -O3 -fno-tree-loop-distribute-patterns
    memset no  attr-O2.c   -O0
    memset no  attr-O2.c   -O3
    memset no  attr-Os.c   -O3
    memset no  pragma-O2.c -O3
    memset yes attr-ldp.c  -O2
    memset yes pragma-ldp.c   -O3
    memset no  pragma-noldp.c -O2 -ftree-loop-distribute-patterns

    latecombine() { # <want yes|no> <file> <options...>
        local want=$1 f=$2; shift 2
        local dumpdir
        dumpdir=$(mktemp -d "$work/d.XXXXXX") || { bad "cannot create dump directory"; return; }
        if ! "$cc" "$@" -fdump-rtl-late_combine1 -dumpdir "$dumpdir/" -c -o "$work/out.o" "$work/$f" 2>"$work/err"; then
            bad "$f $*: compile failed: $(head -1 "$work/err")"; return; fi
        # The dump of a pass that is gated off is empty or holds no function.
        local got=no dump rc
        for dump in "$dumpdir/"*late_combine1*; do
            [[ -e "$dump" ]] || continue
            rc=0
            grep -q '^;; Function' "$dump" || rc=$?
            case $rc in 0) got=yes;; 1) ;; *) bad "$f $*: dump search failed ($rc)"; return;; esac
        done
        [[ "$got" == "$want" ]] && ok "$f $*: late-combine $got" || bad "$f $*: late-combine $got, want $want"
    }
    latecombine no  plain.c     -O1
    latecombine yes plain.c     -O2
    latecombine yes plain.c     -Os
    latecombine yes plain.c     -O3
    latecombine no  plain.c     -O2 -fno-late-combine-instructions
    latecombine yes attr-O2.c   -O0
    latecombine yes pragma-O2.c -O1
    latecombine no  attr-nolc.c -O2

    subquad() { # <want yes|no> <declaration> <label>
        local want=$1
        printf '%s\nint g (void) { return 0; }\n' "$2" > "$work/align.c"
        if ! "$cc" -O2 -c -o "$work/out.o" "$work/align.c" 2>"$work/err"; then bad "$3: compile failed: $(head -1 "$work/err")"; return; fi
        local got=no rc=0
        grep -q 'Wsub-quadword-align' "$work/err" || rc=$?
        case $rc in 0) got=yes;; 1) ;; *) bad "$3: warning search failed ($rc)"; return;; esac
        [[ "$got" == "$want" ]] && ok "$3: warning $got" || bad "$3: warning $got, want $want"
    }
    subquad yes 'int a __attribute__((aligned(4)));' "static aligned(4)"
    subquad yes 'static char b[3] __attribute__((aligned(8))); char *pb (void) { return b; }' "file-static aligned(8), used"
    subquad no  'static char u[3] __attribute__((aligned(8)));' "file-static aligned(8), unused (never emitted)"
    subquad no  'int c __attribute__((aligned(16)));' "aligned(16)"
    subquad no  'const int k __attribute__((aligned(4))) = 1; const int *pk (void) { return &k; }' "read-only aligned(4)"
    subquad yes 'int t[2] __attribute__((aligned(4), section(".mydata"))) = { 1, 2 };' "writable aligned(4) in a user section"
    subquad no  'void (*ct[1]) (void) __attribute__((aligned(4), section(".ctors"))) = { 0 };' "constructor list in .ctors"
    subquad no  'void (*ia[1]) (void) __attribute__((aligned(4), section(".init_array.00100"))) = { 0 };' "init_array.NNNNN list"
    subquad no  'int d;' "default alignment"
    subquad no  'extern int e __attribute__((aligned(4))); int *pe = &e;' "extern declaration"
    subquad no  'int f2 (void) { int l __attribute__((aligned(4))) = 1; return *(volatile int *)&l; }' "local aligned(4)"

    # Two sub-quadword stores through restrict pointers may hit one quadword
    # (restrict promises only that the ints do not overlap): each store's
    # read-modify-write must finish before the next one's re-read.
    rmw_order() { # <label> <C source of pair()>
        printf '%s\n' "$2" > "$work/rmw.c"
        if ! "$cc" -O2 -S -o "$work/rmw.s" "$work/rmw.c" 2>"$work/err"; then bad "$1: compile failed: $(head -1 "$work/err")"; return; fi
        local seq
        seq=$(awk '/^pair:/{on=1} on && /^[ \t]+(lq|stq)/{printf "%s ", $1} on && /\.size/{exit}' "$work/rmw.s") || { bad "$1: reading assembly failed"; return; }
        [[ "$seq" == "lqd stqd lqd stqd " ]] && ok "$1: $seq" || bad "$1: order '$seq', want 'lqd stqd lqd stqd '"
    }
    rmw_order "restrict stores stay ordered" 'void pair (int *restrict p, int *restrict q, int x, int y) { *p = x; *q = y; }'
    rmw_order "plain stores stay ordered" 'void pair (int *p, int *q, int x, int y) { *p = x; *q = y; }'

    # 0043: a 10-element word copy between two misaligned offsets of global
    # arrays uses pointer (d-form) loads and stores, not base + index ones
    # that need an add for the rotate; a loop of at most 3 trips keeps the
    # base + index form.
    memform() { # <label> <want> <function> <C source>
        printf '%s\n' "$4" > "$work/mf.c"
        if ! "$cc" -O2 -S -o "$work/mf.s" "$work/mf.c" 2>"$work/err"; then bad "$1: compile failed: $(head -1 "$work/err")"; return; fi
        local seq
        seq=$(awk -v fn="$3" '$0 == fn ":" {on=1} on && /^[ \t]+(lq|stq)/{printf "%s ", $1} on && /\.size/{exit}' "$work/mf.s") || { bad "$1: reading assembly failed"; return; }
        [[ "$seq" == "$2" ]] && ok "$1: $seq" || bad "$1: '$seq', want '$2'"
    }
    memform "10-trip word copy uses pointer loads and stores" "lqd lqd stqd " copy10 \
        'unsigned int src[2048], dst[2048]; void copy10 (unsigned int i, unsigned int j, unsigned int key) { for (int k = 0; k < 10; k++) dst[j + k] = src[i + k] ^ key; }'
    # The gate counts back branches: 8 trips keep base + index, 9 switch.
    # The early exit keeps the trip count unknown (0045 charges a loop with
    # a constant trip count whatever its size).
    memform "8-trip word copy keeps base + index" "lqx lqx stqx " copy8 \
        'unsigned int src[2048], dst[2048]; void copy8 (unsigned int i, unsigned int j, unsigned int key) { for (int k = 0; k < 8; k++) { if (src[i + k] == key) break; dst[j + k] = src[i + k] ^ key; } }'
    memform "9-trip word copy uses pointer loads and stores" "lqd lqd stqd " copy9 \
        'unsigned int src[2048], dst[2048]; void copy9 (unsigned int i, unsigned int j, unsigned int key) { for (int k = 0; k < 9; k++) { if (src[i + k] == key) break; dst[j + k] = src[i + k] ^ key; } }'
    # 0045: an inner loop of exactly 3 trips over a misaligned row (the
    # particles kernel) addresses through pointers, not base + index.
    memform "exact 3-trip inner loop uses pointer loads and stores" "lqd lqd lqd stqd lqd stqd " clamp3 \
        'float pp[1024][3], pv[1024][3]; unsigned int clamp3 (int n) { unsigned int b = 0; for (int i = 0; i < n; i++) for (int a = 0; a < 3; a++) { float p = pp[i][a] + pv[i][a] * 0.125f; if (p > 10.0f) { p = 10.0f; pv[i][a] = -pv[i][a]; b++; } pp[i][a] = p; } return b; }'
    memform "3-trip loop keeps base + index" "lqx lqx stqx " copy3 \
        'unsigned int src[2048], dst[2048]; void copy3 (unsigned int i, unsigned int j, unsigned int key) { for (int k = 0; k < 3; k++) { if (src[i + k] == key) break; dst[j + k] = src[i + k] ^ key; } }'
    # 0044: the codegen bench tokenizer compares a loaded byte against
    # character constants; each compare must branch without a byte compare
    # and its xsbh (GCC 16 before 0044: 7 of each at -O2 and -O3).
    for lvl in -O2 -O3; do
        if ! "$cc" "$lvl" -fno-exceptions -I"$repo_root/samples/spu/hello-spu-codegen-bench/source" -S \
                -o "$work/sm.s" "$repo_root/samples/spu/hello-spu-codegen-bench/spu/source/kernels.c" 2>"$work/err"; then
            bad "byte compares $lvl: compile failed: $(head -1 "$work/err")"; continue
        fi
        n=$(awk '$0 == "k_state_machine_run:" {on=1} on && /^[ \t]+(ceqbi|clgtbi|cgtbi|xsbh)[ \t]/{n++} on && /\.size/{print n+0; exit}' "$work/sm.s") || { bad "byte compares $lvl: reading assembly failed"; continue; }
        [[ "$n" == 0 ]] && ok "byte compares $lvl: the tokenizer branches on word compares" || bad "byte compares $lvl: ${n:-no function} byte compare/xsbh instructions, want 0"
    done
    # Two byte registers keep the byte compare: widening would extend each
    # operand (andi twice, or xsbh + xshw twice for signed bytes).
    regpair() { # <label> <want> <function> <C source>
        printf '%s\n' "$4" > "$work/rp.c"
        if ! "$cc" -O2 -S -o "$work/rp.s" "$work/rp.c" 2>"$work/err"; then bad "$1: compile failed: $(head -1 "$work/err")"; return; fi
        local seq
        seq=$(awk -v fn="$3" '$0 == fn ":" {on=1} on && /^[ \t]+(andi|xsbh|xshw|clgtb?|cgtb?)[ \t]/{printf "%s ", $1} on && /\.size/{exit}' "$work/rp.s") || { bad "$1: reading assembly failed"; return; }
        [[ "$seq" == "$2" ]] && ok "$1: $seq" || bad "$1: '$seq', want '$2'"
    }
    regpair "unsigned byte registers keep the byte compare" "clgtb xsbh " rr \
        'extern void g (void); void rr (unsigned char *p) { unsigned char a = p[0], b = p[1]; if (a > b) g (); }'
    regpair "signed byte registers keep the byte compare" "cgtb xsbh " rs \
        'extern void g (void); void rs (signed char *p) { signed char a = p[0], b = p[1]; if (a > b) g (); }'
fi

if [[ $fail -ne 0 ]]; then printf 'FAIL: spu-gcc16-opt-defaults-test\n'; exit 1; fi
printf 'PASS: spu-gcc16-opt-defaults-test%s\n' "${SPU16_GCC:+ (compiler mode)}"
