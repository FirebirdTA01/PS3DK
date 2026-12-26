#!/usr/bin/env bash
# inline-function-qualifier: `inline` is a function qualifier the hardware compiler accepts
# and ignores.  The general path lexed it as an identifier and rejected it as
# an unknown type name, so every shader that declared an inline helper - 110
# of the internet survey's remaining refusals - failed to compile.  The
# established compiler emits the same program with or without inline, and refuses it on
# a non-function (C1005 "inline modifier only for functions").
#
# The accepting fixtures are compared BYTE FOR BYTE with an inline-free
# control, so the assertion is "inline changed nothing", not merely "it
# compiled".  The negative must refuse with exit 1 and no container.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
[[ -n "$compiler" ]] || compiler="$repo_root/tools/rsx-cg-compiler/build/rsx-cg-compiler"
[[ -x "$compiler" ]] || fail "rsx-cg-compiler not executable: $compiler"

work="${TMPDIR:-/tmp}/ps3dk-inline-qualifier-test.$$"
mkdir -p "$work"; trap 'rm -rf "$work"' EXIT
shaders="$repo_root/tools/rsx-cg-compiler/tests/shaders"

run_one() {
    local stem="$1"
    local profile="${2:-sce_fp_rsx}"
    set +e
    ( ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
      timeout "${PS3TC_SHADER_TEST_TIMEOUT:-20s}" "$compiler" -p "$profile" \
          --emit-container "$work/$stem.container" "$shaders/$stem.cg" ) \
        >"$work/$stem.log" 2>&1
    local rc=$?
    set -e
    return $rc
}

# Compile the inline-free control once; every accepting fixture matches it.
control=fp_inline_function_control_f
rc=0
run_one "$control" || rc=$?
[[ $rc -eq 0 && -s "$work/$control.container" ]] || { tail -n 5 "$work/$control.log" >&2; fail "control $control did not compile (exit $rc)"; }

must_match() {
    local stem="$1" why="$2"
    local rc=0
    run_one "$stem" || rc=$?
    [[ $rc -eq 0 ]] || { tail -n 5 "$work/$stem.log" >&2; fail "$stem exited $rc; the established compiler accepts it ($why)"; }
    [[ -s "$work/$stem.container" ]] || fail "$stem exited 0 but wrote no container"
    cmp -s "$work/$stem.container" "$work/$control.container" \
        || fail "$stem: container differs from the inline-free control - inline was not a no-op ($why)"
    printf '  %-32s == %s\n' "$stem" "$control"
}

must_match fp_inline_function_f        "inline on a function is ignored"
must_match fp_inline_static_function_f "static inline is accepted and inline ignored"

must_control_match() {
    local stem="$1" control="$2" profile="$3"
    local rc=0
    run_one "$control" "$profile" || rc=$?
    [[ $rc -eq 0 && -s "$work/$control.container" ]] || { tail -n 5 "$work/$control.log" >&2; fail "control $control did not compile (exit $rc)"; }
    rc=0
    run_one "$stem" "$profile" || rc=$?
    [[ $rc -eq 0 ]] || { tail -n 5 "$work/$stem.log" >&2; fail "$stem exited $rc; the established compiler accepts it"; }
    [[ -s "$work/$stem.container" ]] || fail "$stem exited 0 but wrote no container"
    cmp -s "$work/$stem.container" "$work/$control.container" || fail "$stem differs from $control"
    printf '  %-32s == %s\n' "$stem" "$control"
}

must_control_match fp_inline_after_type_function_f fp_inline_after_type_function_control_f sce_fp_rsx
must_control_match fp_inline_after_type_static_function_f fp_inline_after_type_static_function_control_f sce_fp_rsx
must_control_match fp_inline_after_type_inline_file_f fp_inline_after_type_function_control_f sce_fp_rsx
must_control_match fp_inline_after_type_static_file_f fp_inline_after_type_static_function_control_f sce_fp_rsx
must_control_match fp_inline_after_type_static_inline_file_f fp_inline_after_type_static_function_control_f sce_fp_rsx
must_control_match fp_inline_after_type_inline_static_file_f fp_inline_after_type_static_function_control_f sce_fp_rsx
must_control_match fp_inline_after_type_inline_inline_file_f fp_inline_after_type_function_control_f sce_fp_rsx
# static after the type of a constant: no external parameter.
must_control_match fp_static_after_type_constant_f fp_static_after_type_constant_control_f sce_fp_rsx
must_control_match fp_static_after_type_uniform_f fp_static_after_type_uniform_control_f sce_fp_rsx

must_refuse_once() {
    local stem="$1" profile="${2:-sce_fp_rsx}" message="${3:-inline modifier only for functions}"
    local rc=0
    run_one "$stem" "$profile" || rc=$?
    [[ $rc -eq 1 ]] || { tail -n 5 "$work/$stem.log" >&2; fail "$stem exited $rc; inline on a non-function must be an ordinary refusal (exit 1), as the established compiler refuses it (C1005)"; }
    [[ ! -s "$work/$stem.container" ]] || fail "$stem refused but still wrote a container"
    [[ "$(grep -c "^.*: error: $message\$" "$work/$stem.log")" -eq 1 ]] \
        || { cat "$work/$stem.log" >&2; fail "$stem did not report $message exactly once"; }
    [[ "$(grep -c ': error:' "$work/$stem.log")" -eq 1 ]] \
        || { cat "$work/$stem.log" >&2; fail "$stem produced a diagnostic cascade"; }
    printf '  %-32s refused once: %s\n' "$stem" "$message"
}

for stem in fp_static_twice_after_type_f fp_static_twice_constant_f fp_static_twice_function_f fp_static_twice_around_f fp_static_twice_inline_cg; do
    must_refuse_once "$stem" sce_fp_rsx "storage class specified twice"  # C1062
done
for stem in fp_typedef_with_storage_cg fp_typedef_with_inline_cg fp_typedef_with_static_cg fp_typedef_with_uniform_cg; do
    must_refuse_once "$stem" sce_fp_rsx "a typedef cannot have a storage class"  # C1065
done
must_refuse_once fp_local_uniform_cg sce_fp_rsx "a local variable cannot be uniform"  # C5056
must_refuse_once fp_inline_variable_f
must_refuse_once fp_inline_local_variable_f
must_refuse_once fp_inline_struct_member_f
must_refuse_once fp_inline_for_init_f
must_refuse_once fp_inline_after_type_variable_f
must_refuse_once fp_inline_after_type_local_variable_f
must_refuse_once fp_inline_after_type_struct_member_f
must_refuse_once fp_inline_after_type_for_init_f
must_refuse_once fp_inline_after_type_struct_members_f
must_refuse_once fp_inline_after_type_multi_local_f
must_refuse_once fp_inline_after_type_multi_file_f

must_control_match vp_inline_after_type_function_v vp_inline_after_type_function_control_v sce_vp_rsx
must_control_match vp_inline_after_type_static_function_v vp_inline_after_type_static_function_control_v sce_vp_rsx
must_control_match vp_inline_after_type_inline_file_v vp_inline_after_type_function_control_v sce_vp_rsx
must_control_match vp_inline_after_type_static_file_v vp_inline_after_type_static_function_control_v sce_vp_rsx
must_control_match vp_inline_after_type_static_inline_file_v vp_inline_after_type_static_function_control_v sce_vp_rsx
must_control_match vp_inline_after_type_inline_static_file_v vp_inline_after_type_static_function_control_v sce_vp_rsx
must_control_match vp_inline_after_type_inline_inline_file_v vp_inline_after_type_function_control_v sce_vp_rsx

must_refuse_once vp_inline_after_type_variable_v sce_vp_rsx
must_refuse_once vp_inline_after_type_local_variable_v sce_vp_rsx
must_refuse_once vp_inline_after_type_struct_member_v sce_vp_rsx
must_refuse_once vp_inline_after_type_for_init_v sce_vp_rsx

# Qualifiers on an entry, a void or a struct-typed function are accepted, so
# these rows compare against an inline-free control of the same program.
must_control_match fp_inline_after_type_entry_f fp_inline_after_type_entry_control_f sce_fp_rsx
must_control_match vp_inline_after_type_entry_v vp_inline_after_type_entry_control_v sce_vp_rsx
must_control_match fp_inline_after_type_void_f fp_inline_after_type_void_control_f sce_fp_rsx
must_control_match vp_inline_after_type_void_v vp_inline_after_type_void_control_v sce_vp_rsx
must_control_match fp_inline_after_type_struct_f fp_inline_after_type_struct_control_f sce_fp_rsx
must_control_match vp_inline_after_type_struct_v vp_inline_after_type_struct_control_v sce_vp_rsx

printf 'inline-qualifier-test: ok (inline on a function is a no-op matching the control; inline on a non-function is refused once)\n'
printf 'PASS: inline-qualifier-test\n'
