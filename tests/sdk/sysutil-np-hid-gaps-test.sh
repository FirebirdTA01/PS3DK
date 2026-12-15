#!/usr/bin/env bash
# Verify the sys/memory, sys/ppu_thread, sysutil, NP, cell/http,
# cell/keyboard, cell/pad debug, and netinet/tcp header fixes:
#   - compile pin across C99, C++98, and C++17 in ILP32 and LP64
#   - standalone <sys/ppu_thread.h> compile with -Werror=return-type
#   - standalone <cell/sysutil.h> compile for CELL_SYSUTIL_ERROR_*
#   - standalone <np.h> compile for SCE_NP_{BASIC,COMMUNITY_SERVER}_ERROR_*
#   - negative compile check that CellKbLed and CellKbMkey are removed
#   - link all four cellPadDbg* symbols against -ldbg_libio_stub in ILP32 and LP64
#
# Skips without PS3DEV (CI has no PPU compiler); run it in the release gate.
# usage: sysutil-np-hid-gaps-test.sh [--ps3dev DIR] [--no-tree-include]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-${PS3DK:-}}"
use_tree_include=1
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --no-tree-include) use_tree_include=0; shift ;;
        *) echo "usage: $0 [--ps3dev DIR] [--no-tree-include]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "sysutil-np-hid-gaps: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi

bin="$ps3dev/ppu/bin/powerpc64-ps3-elf"
[ -x "$bin-gcc" ] || [ -x "$bin-gcc.exe" ] || {
    echo "sysutil-np-hid-gaps: FAIL: no PPU compiler under $ps3dev"
    exit 1
}

incs=()
if [ "$use_tree_include" -eq 1 ]; then
    incs=("-I$root/sdk/include")
fi

work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT

status=0
fail() { echo "sysutil-np-hid-gaps: FAIL: $*"; status=1; }
ok()   { echo "sysutil-np-hid-gaps: ok   $*"; }

src="$root/tests/sdk/sysutil-np-hid-gaps-test.c"

# 1. Full pin compile across C99, C++98, C++17 in ILP32 and LP64
for lang in c c++; do
    drv="$bin-gcc"; stds="-std=c99"
    [ "$lang" = c++ ] && { drv="$bin-g++"; stds="-std=c++98 -std=c++17"; }
    for std in $stds; do
        for abi in "" -mlp64; do
            label="compile $lang $std ${abi:-ilp32}"
            log="$work/c_${lang}_${std#-std=}_${abi:-ilp32}.log"
            if "$drv" -x "$lang" "$std" $abi -Wall -Wextra -Werror \
                    "${incs[@]}" -c "$src" -o "$work/pin.o" > "$log" 2>&1; then
                ok "$label"
            else
                fail "$label: $(head -n 3 "$log" | tr '\n' ' ')"
            fi
        done
    done
done

# 2. Standalone header visibility checks
cat > "$work/ppu_thread_only.c" << 'EOF'
#include <sys/ppu_thread.h>
int end_thread(void)
{
    uint64_t f = SYS_PPU_THREAD_CREATE_JOINABLE;
    sys_ppu_thread_exit(f);
}
EOF
for abi in "" -mlp64; do
    label="standalone sys/ppu_thread.h ${abi:-ilp32}"
    log="$work/ppu_only_${abi:-ilp32}.log"
    if "$bin-gcc" -std=c99 $abi -Wall -Wextra -Werror "${incs[@]}" \
            -c "$work/ppu_thread_only.c" -o "$work/ppu_only.o" > "$log" 2>&1; then
        ok "$label"
    else
        fail "$label: $(head -n 3 "$log" | tr '\n' ' ')"
    fi
done

cat > "$work/cell_sysutil_only.c" << 'EOF'
#include <cell/sysutil.h>
int check_busy(void) { return (int)CELL_SYSUTIL_ERROR_BUSY; }
EOF
log="$work/cell_sysutil_only.log"
if "$bin-gcc" -std=c99 -Wall -Wextra -Werror "${incs[@]}" \
        -c "$work/cell_sysutil_only.c" -o "$work/cell_sysutil_only.o" > "$log" 2>&1; then
    ok "standalone cell/sysutil.h CELL_SYSUTIL_ERROR_BUSY"
else
    fail "standalone cell/sysutil.h: $(head -n 3 "$log" | tr '\n' ' ')"
fi

cat > "$work/np_only.c" << 'EOF'
#include <np.h>
uint32_t check_np_errs(void)
{
    return SCE_NP_BASIC_ERROR_BUSY ^ SCE_NP_COMMUNITY_SERVER_ERROR_BAD_REQUEST;
}
EOF
log="$work/np_only.log"
if "$bin-gcc" -std=c99 -Wall -Wextra -Werror "${incs[@]}" \
        -c "$work/np_only.c" -o "$work/np_only.o" > "$log" 2>&1; then
    ok "standalone np.h NP error codes"
else
    fail "standalone np.h: $(head -n 3 "$log" | tr '\n' ' ')"
fi

# 2b. sysutil_common.h + cell/sysutil_sysparam.h in both orders under -Wall -Werror
cat > "$work/sysparam_order1.c" << 'EOF'
#include <sysutil/sysutil_common.h>
#include <cell/sysutil_sysparam.h>
int check_sysparam_1(void)
{
    return CELL_SYSUTIL_LANG_JAPANESE + CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CROSS +
           CELL_SYSUTIL_DATE_FMT_MMDDYYYY + CELL_SYSUTIL_TIME_FMT_CLOCK24 +
           CELL_SYSUTIL_SYSTEMPARAM_ID_LANG;
}
EOF
cat > "$work/sysparam_order2.c" << 'EOF'
#include <cell/sysutil_sysparam.h>
#include <sysutil/sysutil_common.h>
int check_sysparam_2(void)
{
    return CELL_SYSUTIL_LANG_TURKISH + CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CIRCLE +
           CELL_SYSUTIL_DATE_FMT_YYYYMMDD + CELL_SYSUTIL_TIME_FMT_CLOCK12 +
           CELL_SYSUTIL_ERROR_BUSY;
}
EOF
for order in 1 2; do
    label="sysutil_common + cell/sysutil_sysparam order $order"
    log="$work/sysparam_order${order}.log"
    if "$bin-gcc" -std=c99 -Wall -Wextra -Werror "${incs[@]}" \
            -c "$work/sysparam_order${order}.c" -o "$work/sysparam_order${order}.o" > "$log" 2>&1; then
        ok "$label"
    else
        fail "$label: $(head -n 3 "$log" | tr '\n' ' ')"
    fi
done

# 2c. np.h + cell/sysutil_avc.h in both orders under -Wall -Wextra -Werror
cat > "$work/np_avc_order1.c" << 'EOF'
#include <np.h>
#include <cell/sysutil_avc.h>
size_t check_np_avc_1(void)
{
    SceNpId id;
    SceNpRoomId room;
    return sizeof(id) + sizeof(room);
}
EOF
cat > "$work/np_avc_order2.c" << 'EOF'
#include <cell/sysutil_avc.h>
#include <np.h>
size_t check_np_avc_2(void)
{
    SceNpId id;
    SceNpRoomId room;
    return sizeof(id) + sizeof(room);
}
EOF
for order in 1 2; do
    label="np.h + cell/sysutil_avc.h order $order"
    log="$work/np_avc_order${order}.log"
    if "$bin-gcc" -std=c11 -Wall -Wextra -Werror "${incs[@]}" \
            -c "$work/np_avc_order${order}.c" -o "$work/np_avc_order${order}.o" > "$log" 2>&1; then
        ok "$label"
    else
        fail "$label: $(head -n 3 "$log" | tr '\n' ' ')"
    fi
done

# 3. Negative checks: CellKbLed and CellKbMkey must no longer exist
for bad in CellKbLed CellKbMkey; do
    cat > "$work/neg_${bad}.c" << EOF
#include <cell/keyboard.h>
${bad} x;
EOF
    if "$bin-gcc" -std=c99 "${incs[@]}" -fsyntax-only "$work/neg_${bad}.c" > /dev/null 2>&1; then
        fail "negative check: $bad unexpectedly still compiles"
    else
        ok "negative check: $bad rejected"
    fi
done

# 4. Link test for cellPadDbg* against -ldbg_libio_stub in ILP32 and LP64
for abi in "" -mlp64; do
    label="link ${abi:-ilp32}"
    log="$work/link_${abi:-ilp32}.log"
    if "$bin-gcc" -std=c99 $abi -Wall -Wextra -Werror "${incs[@]}" \
            "$src" -ldbg_libio_stub -o "$work/pin_${abi:-ilp32}.elf" > "$log" 2>&1; then
        ok "$label"
    else
        fail "$label: $(head -n 3 "$log" | tr '\n' ' ')"
    fi
done

exit "$status"
