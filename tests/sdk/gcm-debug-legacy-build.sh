# gcm-debug-legacy-build.sh - sourced by the GCM debug tests: build the
# rsx-legacy emitters (commands.c, buffer.c) for the host with
# CELL_GCM_DEBUG, so the public cellGcm* layer and the legacy paths run in
# the host harnesses.  Same shims as gcm-method-data-test.sh, plus __sync.
#
# usage (after setting root, work, CC): legacy_build OUT_PREFIX
legacy_build() {
    local out=$1 shim="$work/shim"
    mkdir -p "$shim/sys"
    printf '#include_next <ppu-types.h>\n#undef ATTRIBUTE_PRXPTR\n#define ATTRIBUTE_PRXPTR\n' > "$shim/ppu-types.h"
    : > "$shim/ppc-asm.h"
    printf '#define __cntlzw(x) ((x) ? (unsigned)__builtin_clz(x) : 32u)\n#define __sync() __sync_synchronize()\n' > "$shim/ppu_intrinsics.h"
    cat > "$shim/sys/lv2_types.h" <<'SHIM'
#define lv2_fn_to_callback_ea lv2_fn_to_callback_ea_target
#include_next <sys/lv2_types.h>
#undef lv2_fn_to_callback_ea
#define lv2_fn_to_callback_ea(fn) ((uintptr_t)(fn))
SHIM
    local src="$root/sdk/libgcm_cmd/src"
    local inc=(-I "$shim" -I "$root/sdk/include" -I "$root/sdk/include/rsx" -I "$src/rsx_legacy" -I "$root/sdk/libgcm_cmd/include")
    # The legacy sources build as the SDK builds them: no -Werror.
    "$CC" -std=gnu11 -O1 -w -DCELL_GCM_DEBUG "${inc[@]}" -DLIBRSX_INTERNAL -c "$src/rsx_legacy/commands.c" -o "$out-commands.o"
    "$CC" -std=gnu11 -O1 -w -DCELL_GCM_DEBUG "${inc[@]}" -c "$src/rsx_legacy/buffer.c" -o "$out-buffer.o"
    LEGACY_OBJS=("$out-commands.o" "$out-buffer.o")
    # Program helpers the emitters call (init.c and mm.c need the system).
    local f
    for f in fragment_program vertex_program rsx_internal; do
        "$CC" -std=gnu11 -O1 -w -DCELL_GCM_DEBUG "${inc[@]}" -DLIBRSX_INTERNAL -c "$src/rsx_legacy/$f.c" -o "$out-$f.o"
        LEGACY_OBJS+=("$out-$f.o")
    done
    LEGACY_INC=("${inc[@]}")
}
