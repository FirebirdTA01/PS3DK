#!/usr/bin/env bash
# spu-elf-to-ppu-obj to-bin writes a SPURS job binary as a plain file: the
# same bytes wrap --format jobbin2|binary embeds in its PPU object's .spu_image
# section, written as-is.
#
# Builds a SPURS job ELF (e_flags 1, -mspurs-job) and a job-queue job ELF
# (e_flags 2, -mspurs-job-initialize) with the installed SPU compiler, then:
#
#   - to-bin --format jobbin2 JOB.elf OUT.bin: OUT.bin is the .spu_image
#     section of wrap --format jobbin2's object, byte for byte;
#   - to-bin --format binary JQ.elf OUT.bin: same against wrap --format
#     binary's object;
#   - section_matches refuses a file cut by 200 and by 130 bytes;
#   - the default output name is INPUT with .bin instead of .elf;
#   - an ELF that is not a job (e_flags 0) is refused with a clear message;
#   - an image with a reference to a PPU symbol is refused;
#   - --format elf and --format task are refused (to-bin writes job binaries
#     only).
#
# Skips without a SPU compiler (PS3DEV/spu/bin/spu-elf-gcc); run it in the
# release gate.
# usage: spu-elf-to-bin-test.sh [--ps3dev DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
[ $# -gt 0 ] && [ "${1:-}" = "--ps3dev" ] && ps3dev="$2"
if [ -z "$ps3dev" ]; then
    echo "spu-elf-to-bin: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
spucc="$ps3dev/spu/bin/spu-elf-gcc"
[ -x "$spucc" ] || spucc="$spucc.exe"
[ -x "$spucc" ] || { echo "spu-elf-to-bin: SKIP (no $ps3dev/spu/bin/spu-elf-gcc)"; exit 0; }
ps3dk="${PS3DK:-$ps3dev/ps3dk}"
tool="$root/tools/target/debug/spu-elf-to-ppu-obj"
[ -x "$tool" ] || tool="$root/tools/target/release/spu-elf-to-ppu-obj"
if [ ! -x "$tool" ]; then
    echo "spu-elf-to-bin: building the tool"
    cargo build --manifest-path "$root/tools/Cargo.toml" -p spu-elf-to-ppu-obj || {
        echo "spu-elf-to-bin: FAIL: cannot build tools/spu-elf-to-ppu-obj"; exit 1; }
    tool="$root/tools/target/debug/spu-elf-to-ppu-obj"
fi
objcopy="$ps3dev/ppu/bin/powerpc64-ps3-elf-objcopy"
[ -x "$objcopy" ] || objcopy="$objcopy.exe"
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "spu-elf-to-bin: FAIL: $*"; status=1; }
ok() { echo "spu-elf-to-bin: ok   $*"; }

# ---- build the two job ELFs ------------------------------------------------
# e_flags 1 (job chain job): position-dependent, linked at the load address by
# the job linker script, entry _start owned by libspurs_job's trampoline.
cat > "$work/job.c" <<'EOF'
#include <cell/spurs/job_chain.h>
#include <cell/spurs/job_context.h>
void cellSpursJobMain2(CellSpursJobContext2 *jobContext, CellSpursJob256 *job)
{ (void)jobContext; (void)job; }
EOF
# e_flags 2 (job-queue job with its startup code): -mspurs-job-initialize.
cp "$work/job.c" "$work/jq.c"
if ! "$spucc" -Os -fno-exceptions -I"$ps3dk/spu/include" -mspurs-job \
        -c "$work/job.c" -o "$work/job.o" 2> "$work/job.cerr"; then
    fail "e_flags=1 job does not compile: $(head -1 "$work/job.cerr")"; status=1
fi
if ! "$spucc" -Os -fno-exceptions -I"$ps3dk/spu/include" -mspurs-job-initialize \
        -c "$work/jq.c" -o "$work/jq.o" 2> "$work/jq.cerr"; then
    fail "e_flags=2 job does not compile: $(head -1 "$work/jq.cerr")"; status=1
fi
link_job() { # <obj> <out.elf> <e_flags want> <job flag> <job lib>
    local obj="$1" out="$2" want="$3" flag="$4" lib="$5"
    if ! "$spucc" "$flag" -nostartfiles -Wl,--gc-sections \
            -Wl,--require-defined=_start -Wl,-q \
            -L"$ps3dk/spu/lib" -T"$ps3dk/spu/ldscripts/spurs_job.ld" \
            "$obj" "-l$lib" -lspurs -o "$out" 2> "$work/link.err"; then
        fail "link $out failed: $(head -1 "$work/link.err")"; return 1
    fi
    local flags
    flags=$("$ps3dev/spu/bin/spu-elf-readelf" -h "$out" 2>/dev/null | awk -F': *' '/Flags/{print $2}' | tr -d ' ')
    [ "$flags" = "$want" ] || { fail "$out has e_flags $flags, wanted $want"; return 1; }
}
link_job "$work/job.o" "$work/job.elf" 0x1 -mspurs-job spurs_job || status=1
link_job "$work/jq.o" "$work/jq.elf" 0x2 -mspurs-job-initialize spurs_jq || status=1
[ $status -eq 0 ] || { echo "spu-elf-to-bin: FAIL"; exit 1; }
ok "built an e_flags=1 job ELF and an e_flags=2 job-queue job ELF"

# ---- to-bin vs wrap: the file is the object's .spu_image data ---------------
# A non-job ELF (e_flags 0) must be refused.  Build a real, linked SPU ELF
# first so the refusal is tested for real, not skipped.
cat > "$work/plain.c" <<'EOF'
int main(void) { return 0; }
EOF
if ! "$spucc" -Os -nostartfiles "$work/plain.c" -o "$work/plain.elf" 2>/dev/null; then
    fail "cannot build a non-job SPU ELF for the refusal check"
fi
if ! "$tool" to-bin "$work/plain.elf" "$work/policy.bin" 2> "$work/policy.err"; then
    if grep -qiE 'e_flags' "$work/policy.err"; then
        ok "to-bin refuses a non-job ELF: $(head -1 "$work/policy.err" | sed 's/^spu-elf-to-ppu-obj: //')"
    else
        fail "to-bin refused a non-job ELF but without a clear message: $(head -1 "$work/policy.err")"
    fi
elif [ -s "$work/policy.bin" ]; then
    fail "to-bin accepted a non-job ELF (e_flags 0) and wrote $(stat -c%s "$work/policy.bin") bytes"
else
    fail "to-bin accepted a non-job ELF (e_flags 0) and wrote an empty file"
fi

# section_matches returns 0 only when $1 is the .spu_image data of $2: the
# file matches the section's start, and the section's tail beyond the file is
# all zero and fewer than 128 bytes (the section is padded, so the size
# need not match exactly). A cut
# inside the padding is by definition not an error; the fault controls below
# cut at least 128 bytes, or into non-zero data.
section_matches() { # <file> <wrap object>
    local bin="$1" obj="$2" nbin nsec pad zeros
    "$objcopy" -O binary --only-section=.spu_image "$obj" "$work/sec.bin" 2>/dev/null || return 2
    nbin=$(stat -c%s "$bin" 2>/dev/null || stat -f%z "$bin")
    nsec=$(stat -c%s "$work/sec.bin" 2>/dev/null || stat -f%z "$work/sec.bin")
    [ "$nbin" -le "$nsec" ] || return 1
    cmp -s <(head -c "$nbin" "$work/sec.bin") "$bin" || return 1
    pad=$((nsec - nbin))
    [ "$pad" -lt 128 ] || return 1
    if [ "$pad" -gt 0 ]; then
        head -c "$pad" /dev/zero > "$work/sec_pad_zeros"
        cmp -s "$work/sec_pad_zeros" <(tail -c +"$((nbin + 1))" "$work/sec.bin") || return 1
    fi
    return 0
}

compare_section() { # <tobin file> <wrap object> <label>
    local bin="$1" obj="$2" label="$3"
    section_matches "$bin" "$obj"
    case $? in
        0) ok "$label: the file is the .spu_image data, byte for byte" ;;
        2) fail "$label: cannot read .spu_image from $obj" ;;
        *) fail "$label: the file differs from the .spu_image data" ;;
    esac
}

if [ $status -eq 0 ]; then
    if "$tool" to-bin --format jobbin2 --verbose "$work/job.elf" "$work/job_tobin.bin" 2> "$work/tb.err"; then
        if "$tool" wrap --spu-elf "$work/job.elf" --output "$work/job_wrap.ppu.o" \
                --symbol-base job --format jobbin2 2> "$work/wrap_job.err"; then
            compare_section "$work/job_tobin.bin" "$work/job_wrap.ppu.o" "jobbin2"
        else
            fail "wrap --format jobbin2 failed on a job ELF: $(head -1 "$work/wrap_job.err")"
        fi
    else
        fail "to-bin --format jobbin2 failed: $(head -1 "$work/tb.err")"
    fi
    if "$tool" to-bin --format binary --verbose "$work/jq.elf" "$work/jq_tobin.bin" 2> "$work/tb.err"; then
        if "$tool" wrap --spu-elf "$work/jq.elf" --output "$work/jq_wrap.ppu.o" \
                --symbol-base jq --format binary 2> "$work/wrap_jq.err"; then
            compare_section "$work/jq_tobin.bin" "$work/jq_wrap.ppu.o" "binary"
        else
            fail "wrap --format binary failed on a job-queue ELF: $(head -1 "$work/wrap_jq.err")"
        fi
    else
        fail "to-bin --format binary failed: $(head -1 "$work/tb.err")"
    fi
fi

# ---- references to PPU symbols cannot be in a plain file ---------------------
# wrap passes them to the PPU link; to-bin must refuse and write nothing.
if [ $status -eq 0 ]; then
    { echo '#include <stdint.h>'; echo '#include <cell/spurs.h>'
      sed 's/^{.*/{ (void)job; *(volatile uint32_t *)jobContext = CELL_SPURS_PPU_SYM(ppu_table); }/' \
        "$work/job.c"; } > "$work/ref.c"
    if "$spucc" -Os -fno-exceptions -I"$ps3dk/spu/include" -mspurs-job-initialize \
            -c "$work/ref.c" -o "$work/ref.o" 2> "$work/ref.cerr" \
            && link_job "$work/ref.o" "$work/ref.elf" 0x2 -mspurs-job-initialize spurs_jq; then
        if "$tool" to-bin --format binary "$work/ref.elf" "$work/ref.bin" 2> "$work/ref.err"; then
            fail "to-bin --format binary accepted an image with a PPU reference"
        elif [ -e "$work/ref.bin" ] || ! grep -q 'ppu_table' "$work/ref.err"; then
            fail "to-bin left a file or does not name the symbol: $(head -1 "$work/ref.err")"
        elif ! "$tool" wrap --spu-elf "$work/ref.elf" --output "$work/ref.ppu.o" \
                --symbol-base ref --format binary 2> "$work/ref.err"; then
            fail "wrap must accept the same image: $(head -1 "$work/ref.err")"
        else
            ok "to-bin refuses a PPU reference that wrap carries"
        fi
    else
        fail "the job with a PPU reference does not build: $(head -1 "$work/ref.cerr")"
    fi
fi

# ---- controls on the section comparison ------------------------------------
# A file cut by 200 bytes (more than the 128-byte padding bound) stops in
# non-zero data; a file cut by 130 bytes stops inside the padding but its
# tail exceeds the bound; section_matches must refuse both, and accept the
# whole section.
if [ $status -eq 0 ]; then
    "$objcopy" -O binary --only-section=.spu_image "$work/job_wrap.ppu.o" "$work/sec.bin" 2>/dev/null || true
    if [ -s "$work/sec.bin" ]; then
        nsec=$(stat -c%s "$work/sec.bin" 2>/dev/null || stat -f%z "$work/sec.bin")
        head -c $((nsec - 200)) "$work/sec.bin" > "$work/sec_cut200.bin"
        head -c $((nsec - 130)) "$work/sec.bin" > "$work/sec_cut130.bin"
        for cut in 200 130; do
            if section_matches "$work/sec_cut$cut.bin" "$work/job_wrap.ppu.o"; then
                fail "a file cut by $cut bytes still matches .spu_image"
            else
                ok "a file cut by $cut bytes does not match .spu_image"
            fi
        done
        # and the whole section still matches
        if section_matches "$work/sec.bin" "$work/job_wrap.ppu.o"; then
            ok "the whole .spu_image section matches its own dump"
        else
            fail "the whole .spu_image section does not match its own dump"
        fi
    fi
fi

# ---- default output name, and the refused formats ----------------------------
if [ $status -eq 0 ]; then
    rm -f "$work/job.bin"
    if (cd "$work" && "$tool" to-bin job.elf > /dev/null 2>&1) && [ -s "$work/job.bin" ]; then
        ok "the default output name is INPUT with .bin instead of .elf"
    else
        fail "to-bin did not write INPUT.bin by default"
    fi
    for fmt in elf task; do
        if "$tool" to-bin --format "$fmt" "$work/job.elf" "$work/refuse.bin" 2> "$work/refuse.err"; then
            fail "to-bin accepted --format $fmt"
        else
            ok "to-bin refuses --format $fmt"
        fi
    done
fi

[ $status -eq 0 ] && echo "spu-elf-to-bin: PASS" || echo "spu-elf-to-bin: FAIL"
exit $status
