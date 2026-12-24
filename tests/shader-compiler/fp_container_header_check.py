#!/usr/bin/env python3
"""Static NV40 fragment-program (sce_fp_rsx) container header checker.

Verifies that every field of the 22-byte CgBinaryFragmentProgram metadata
block agrees with the decoded microcode, without executing shader values:

  1. container      : valid container bounds, instructionCount == ucodeSize/16,
                      all non-branch opcodes known
  2. color0_h0      : outputFromH0 agrees with writes to COLOR0 (R0 vs H0),
                      checking physical half-word overlap, last-write bank,
                      and unread wrong-bank output writes
  3. mrt_h0         : same bank check for further colour targets COLOR1..3
                      (R2/H4, R3/H6, R4/H8)
  4. depth_replace  : depthReplace flag matches a referenced DEPTH output
                      and a full-precision write to R1.z
  5. register_count : declared registerCount covers the highest 32-bit R-slot
                      read or written by any active instruction operand, and
                      is at least 2 (1 in the empty program)
  6. texcoords_mask : texCoordsInputMask matches TEX0..TEX9 inputs read in ucode
  7. attr_mask      : attributeInputMask matches RSX input bits for all inputs
                      read in ucode (COL0/COL1/FOGC/TEX0..TEX9)
  8. pixel_kill     : pixelKill flag matches presence of KIL (opcode 0x12)

Not checked: partialTexType, texCoords2D and texCoordsCentroid, and a
registerCount higher than needed.

Modes:
  fp_container_header_check.py <compiler> [--repo-root <dir>]
      CI test mode: runs the mutation self-checks, compiles and checks a feature
      matrix (R0, H0, MRT float/half, DEPTH, KIL, TEXCOORD0..9, COL/FOGC/WPOS/
      FACE, hardware loop), compiles all in-repo .fcg shaders, and checks
      shipped/generated PSGL FFP fragment containers.

  fp_container_header_check.py --check <file-or-dir> [...]
      Standalone checker mode: checks every sce_fp_rsx container under the
      given file(s) or directory(ies) and exits 1 if any mismatch is found.
"""

import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fp_sources  # noqa: E402

ARITY = dict(fp_sources.ARITY)
ARITY[0x3C] = 1  # LITEX2_NV40 (1 source)
ARITY[0x3D] = 0  # FENCTR (0 sources, OUT_NONE)

CG_OUT = 4098
CG_COLOR0 = 2757
CG_COLOR1 = 2758
CG_COLOR2 = 2759
CG_COLOR3 = 2760
CG_DEPTH0 = 2933

def type_lanes():
    """Components of each scalar and vector type, numbered as in cg_types.h."""
    path = os.path.join(HERE, "..", "..", "sdk", "include", "Cg", "NV", "cg_datatypes.h")
    with open(path, encoding="utf-8") as fh:
        rows = re.findall(r"^CG_DATATYPE_MACRO\((\w+),\w*,\w+,\w+,(\d+),(\d+),", fh.read(), re.M)
    table = {1025 + i: (name, int(cols)) for i, (name, nrows, cols) in enumerate(rows)
             if nrows == "0" and int(cols) > 0}
    # known from compiled programs
    assert table.get(1048) == ("Float4", 4) and table.get(1070) == ("Fixed", 1), "cg_datatypes.h read wrongly"
    return {number: cols for number, (_name, cols) in table.items()}


TYPE_LANES = type_lanes()

CHECKS = (
    "container",
    "color0_h0",
    "mrt_h0",
    "depth_replace",
    "register_count",
    "texcoords_mask",
    "attr_mask",
    "pixel_kill",
)


def expected_amask(read_inputs):
    m = 0
    for sel in read_inputs:
        if sel == 1:
            m |= 0x0005  # COL0 (front + back diffuse)
        elif sel == 2:
            m |= 0x000A  # COL1 (front + back specular)
        elif sel == 3:
            m |= 0x0010  # FOGC
        elif 4 <= sel <= 11:
            m |= 1 << (14 + (sel - 4))  # TEX0..TEX7 -> bits 14..21
        elif sel == 12:
            m |= 1 << 12  # TEX8 -> bit 12
        elif sel == 13:
            m |= 1 << 13  # TEX9 -> bit 13
    return m


def walk_fp_insns(words):
    i = 0
    while i + 4 <= len(words):
        w = words[i:i + 4]
        is_branch = (w[2] >> 31) & 1
        i += 4
        const = None
        if not is_branch:
            if any((w[s] & 3) == fp_sources.CONST for s in (1, 2, 3)):
                if i + 4 > len(words):
                    raise fp_sources.ContainerError("truncated inline constant")
                const = words[i:i + 4]
                i += 4
        yield w, const, bool(is_branch)
    if i != len(words):
        raise fp_sources.ContainerError("ucode ends mid-instruction")


def check_fp_blob(blob, name="<blob>", full_outputs=False):
    """Return (issues_dict, meta_dict) for an FP container, or (None, None) if non-FP.

    full_outputs: the source writes every component of its colour outputs, so
    each must be written in the bank the header names."""
    issues = {k: [] for k in CHECKS}
    if len(blob) < 32:
        issues["container"].append("file too short (%d bytes)" % len(blob))
        return issues, None

    (profile, _rev, _total, nparams, header_size,
     program_off, ucode_size, _ucode_off) = struct.unpack_from(">8I", blob, 0)
    if profile != fp_sources.FP_PROFILE:
        return None, None

    try:
        words = fp_sources.ucode_words(blob)
        insns = list(walk_fp_insns(words))
    except fp_sources.ContainerError as exc:
        issues["container"].append(str(exc))
        return issues, None

    (ic, amask, _ptt, tcm, _tc2d, _tcc,
     rcnt, outh0, drep, pkill) = struct.unpack_from(">IIIHHHBBBB", blob, program_off)

    if ic != ucode_size // 16:
        issues["container"].append(
            "instructionCount=%d != ucodeSize/16=%d" % (ic, ucode_size // 16)
        )

    out_params = {}
    unreferenced = set()
    if nparams > 0:
        for pi in range(nparams):
            poff = header_size + pi * 48
            (ptype, pres, _pvar, _pres_idx, _pname_off, _pdef, _pemb,
             _psem_off, pdir, _pno, pisref, _pissh) = struct.unpack_from(
                 ">IIIIIIIIIiII", blob, poff)
            if pdir == CG_OUT:
                out_params[pres] = ptype
                if not pisref:
                    unreferenced.add(pres)

    # Physical 128-bit register file model for output slots R0..R4:
    # Each slot R_k has 8 16-bit half-words hw[0..7]:
    #   R_k.x = hw[0..1], R_k.y = hw[2..3], R_k.z = hw[4..5], R_k.w = hw[6..7]
    #   H_{2k}.xyzw = hw[0..3], H_{2k+1}.xyzw = hw[4..7]
    phys = {r: [None] * 8 for r in range(5)}
    last_write_bank = {}
    has_branch = any(is_br for _, _, is_br in insns)
    unread_r = {r: 0 for r in range(5)}
    unread_h = {r: 0 for r in range(5)}

    max_r = -1
    read_inputs = set()
    has_kil = False
    unknown_ops = set()

    for idx, (w, _lit, is_branch) in enumerate(insns):
        if is_branch:
            for r in range(5):
                unread_r[r] = 0
                unread_h[r] = 0
            continue
        op = (w[0] >> 24) & 0x3F
        if op == 0x12:
            has_kil = True
        if op not in ARITY:
            unknown_ops.add(op)
            continue

        # Process source reads first (clears pending unread-write masks)
        for si in range(ARITY[op]):
            sw = w[1 + si]
            rtype = sw & 3
            if rtype == 0:  # TEMP
                shalf = (sw >> 8) & 1
                sreg = (sw >> 2) & 0x3F
                rr = sreg // 2 if shalf else sreg
                if rr > max_r:
                    max_r = rr
                if rr in unread_r:
                    if shalf:
                        if (sreg & 1) == 0:
                            unread_h[rr] = 0
                            unread_r[rr] &= ~0x3
                        else:
                            unread_r[rr] &= ~0xC
                    else:
                        unread_r[rr] = 0
                        unread_h[rr] = 0
            elif rtype == 1:  # INPUT
                read_inputs.add((w[0] >> 13) & 0xF)

        # Process destination write
        no_dest = (w[0] >> 30) & 1
        dst_half = (w[0] >> 7) & 1
        dst_reg = (w[0] >> 1) & 0x3F
        wmask = (w[0] >> 9) & 0xF

        if wmask and not no_dest:
            rr = dst_reg // 2 if dst_half else dst_reg
            if rr > max_r:
                max_r = rr
            if rr in phys:
                if dst_half:
                    half_off = 4 if (dst_reg & 1) else 0
                    for lane in range(4):
                        if wmask & (1 << lane):
                            phys[rr][half_off + lane] = "H"
                    if (dst_reg & 1) == 0:
                        last_write_bank[rr] = ("H", idx, dst_reg, wmask)
                        unread_h[rr] |= wmask
                else:
                    for lane in range(4):
                        if wmask & (1 << lane):
                            phys[rr][2 * lane] = "R"
                            phys[rr][2 * lane + 1] = "R"
                    last_write_bank[rr] = ("R", idx, dst_reg, wmask)
                    unread_r[rr] |= wmask

    if unknown_ops:
        issues["container"].append(
            "unknown opcodes: " + ",".join(hex(o) for o in sorted(unknown_ops))
        )

    def check_color_slot(r_slot, col_label, ptype, is_mrt=False):
        target = "mrt_h0" if is_mrt else "color0_h0"
        nlanes = TYPE_LANES.get(ptype)
        if nlanes is None:
            issues[target].append("%s: type %d is no scalar or vector" % (col_label, ptype))
            return
        if outh0 not in (0, 1):
            issues[target].append("%s: invalid outputFromH0=%d" % (col_label, outh0))
            return
        exp_bank = "H" if outh0 == 1 else "R"
        if full_outputs:
            halves = phys[r_slot][0:nlanes if outh0 else 2 * nlanes]
            if any(half != exp_bank for half in halves):
                issues[target].append(
                    "%s: not every component is written in %s%d: half-words=%s"
                    % (col_label, exp_bank, r_slot * (2 if outh0 else 1), halves)
                )
                return
        if is_mrt and not any(phys[r_slot]):
            return  # the established compiler leaves out a constant zero
        if outh0 == 1:
            active_hw = phys[r_slot][0:nlanes]
            if "R" in active_hw:
                issues[target].append(
                    "%s: outputFromH0=1 (expects H%d), active half-words=%s"
                    % (col_label, 2 * r_slot, active_hw)
                )
                return
            if "H" not in active_hw:
                issues[target].append(
                    "%s: outputFromH0=1 (expects H%d), H%d never written"
                    % (col_label, 2 * r_slot, 2 * r_slot)
                )
                return
        else:
            active_hw = phys[r_slot][0:2 * nlanes]
            if "H" in active_hw:
                issues[target].append(
                    "%s: outputFromH0=0 (expects R%d), active half-words=%s"
                    % (col_label, r_slot, active_hw)
                )
                return
            if "R" not in active_hw:
                issues[target].append(
                    "%s: outputFromH0=0 (expects R%d), R%d never written"
                    % (col_label, r_slot, r_slot)
                )
                return
        if r_slot in last_write_bank and last_write_bank[r_slot][0] != exp_bank:
            bank, lidx, lreg, lmask = last_write_bank[r_slot]
            issues[target].append(
                "%s: outputFromH0=%d (expects %s), last write [%d] wrote %s%d mask=0x%x"
                % (col_label, outh0, exp_bank, lidx, bank, lreg, lmask)
            )
            return
        if not has_branch:
            if outh0 == 1 and unread_r[r_slot]:
                issues[target].append(
                    "%s: outputFromH0=1 (expects H%d), unread write to R%d mask=0x%x"
                    % (col_label, 2 * r_slot, r_slot, unread_r[r_slot])
                )
            elif outh0 == 0 and unread_h[r_slot]:
                issues[target].append(
                    "%s: outputFromH0=0 (expects R%d), unread write to H%d mask=0x%x"
                    % (col_label, r_slot, 2 * r_slot, unread_h[r_slot])
                )

    def check_unreferenced(label, target):
        # Elsewhere nothing can be said: its register may hold other values.
        if full_outputs:
            issues[target].append("%s: marked as unreferenced, but the source writes it" % label)

    if CG_COLOR0 in unreferenced:
        check_unreferenced("COLOR0", "color0_h0")
    if CG_COLOR0 in out_params and CG_COLOR0 not in unreferenced:
        check_color_slot(0, "COLOR0", out_params[CG_COLOR0], is_mrt=False)
    else:
        if outh0 not in (0, 1):
            issues["color0_h0"].append("no COLOR0 output, invalid outputFromH0=%d" % outh0)
        elif outh0 == 1 and not out_params.keys() & {CG_COLOR1, CG_COLOR2, CG_COLOR3} and "H" not in phys[0][0:4]:
            issues["color0_h0"].append("no COLOR0 output, outputFromH0=1 but H0 not written")

    for r_slot, cres, label in (
        (2, CG_COLOR1, "COLOR1"),
        (3, CG_COLOR2, "COLOR2"),
        (4, CG_COLOR3, "COLOR3"),
    ):
        if cres in out_params:
            if cres in unreferenced:
                check_unreferenced(label, "mrt_h0")
                continue
            check_color_slot(r_slot, label, out_params[cres], is_mrt=True)

    has_depth_param = CG_DEPTH0 in out_params and CG_DEPTH0 not in unreferenced
    if CG_DEPTH0 in unreferenced:
        check_unreferenced("DEPTH", "depth_replace")
    if drep not in (0, 1):
        issues["depth_replace"].append("invalid depthReplace=%d" % drep)
    elif bool(drep) != has_depth_param:
        issues["depth_replace"].append(
            "depthReplace=%d but DEPTH param referenced=%s" % (drep, has_depth_param)
        )
    elif drep == 1 and phys[1][4:6] != ["R", "R"]:
        issues["depth_replace"].append(
            "depthReplace=1 but R1.z last write=%s" % (phys[1][4:6],)
        )

    # Every program declares at least two registers, the empty one (a NOP) one.
    is_empty = len(insns) == 1 and not insns[0][2] and (insns[0][0][0] >> 24) & 0x3F == 0
    need_rcnt = max(max_r + 1, 1 if is_empty else 2)
    if need_rcnt > rcnt:
        issues["register_count"].append(
            "registerCount=%d < required %d (highest register R%d)" % (rcnt, need_rcnt, max_r)
        )

    calc_tcm = 0
    for sel in read_inputs:
        if 4 <= sel <= 13:
            calc_tcm |= 1 << (sel - 4)
    if calc_tcm != tcm:
        issues["texcoords_mask"].append(
            "texCoordsInputMask=0x%x != ucode 0x%x" % (tcm, calc_tcm)
        )

    calc_amask = expected_amask(read_inputs)
    if calc_amask != amask:
        issues["attr_mask"].append(
            "attributeInputMask=0x%x != ucode 0x%x" % (amask, calc_amask)
        )

    if pkill not in (0, 1):
        issues["pixel_kill"].append("invalid pixelKill=%d" % pkill)
    elif bool(pkill) != has_kil:
        issues["pixel_kill"].append("pixelKill=%d != ucode has_KIL=%s" % (pkill, has_kil))

    meta = {
        "name": name,
        "ic": ic,
        "rcnt": rcnt,
        "need_rcnt": need_rcnt,
        "outh0": outh0,
        "drep": drep,
        "pkill": pkill,
        "tcm": tcm,
        "amask": amask,
        "has_mrt": any(c in out_params for c in (CG_COLOR1, CG_COLOR2, CG_COLOR3)),
    }
    return issues, meta


def compile_fp(compiler, work_dir, name, src_text):
    cg_path = os.path.join(work_dir, name + ".fcg")
    fpo_path = os.path.join(work_dir, name + ".fpo")
    with open(cg_path, "w", encoding="utf-8") as fh:
        fh.write(src_text)
    proc = subprocess.run(
        [compiler, "-p", "sce_fp_rsx", "-O1", "--emit-container", fpo_path, cg_path],
        capture_output=True, text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError("compile failed for %s: %s" % (name, proc.stderr.strip() or proc.stdout.strip()))
    with open(fpo_path, "rb") as fh:
        return fh.read()


def mutate_subtype_bytes(blob, field_offset, new_bytes):
    mut = bytearray(blob)
    prog_off = struct.unpack_from(">I", mut, 20)[0]
    for i, val in enumerate(new_bytes):
        mut[prog_off + field_offset + i] = val
    return bytes(mut)


def mark_unreferenced(blob, resource):
    """Clear isReferenced of one output."""
    mut = bytearray(blob)
    nparams, header_size = struct.unpack_from(">II", mut, 12)
    for off in range(header_size, header_size + 48 * nparams, 48):
        if struct.unpack_from(">I", mut, off + 4)[0] == resource and struct.unpack_from(">I", mut, off + 32)[0] == CG_OUT:
            struct.pack_into(">I", mut, off + 40, 0)
            return bytes(mut)
    raise AssertionError("no such output")


def mutate_last_h0_write_to_r0(blob):
    """Turn the last H0 write into an R0 write while keeping outputFromH0=1."""
    mut = bytearray(blob)
    ucode_size, ucode_off = struct.unpack_from(">II", mut, 24)
    words = fp_sources.ucode_words(blob)
    # Find last non-branch instruction writing H0
    last_word_idx = None
    i = 0
    while i + 4 <= len(words):
        w = words[i:i + 4]
        is_br = (w[2] >> 31) & 1
        if not is_br:
            no_dest = (w[0] >> 30) & 1
            dst_half = (w[0] >> 7) & 1
            dst_reg = (w[0] >> 1) & 0x3F
            if not no_dest and dst_half == 1 and dst_reg == 0:
                last_word_idx = i
        i += 4
        if not is_br and any((w[s] & 3) == fp_sources.CONST for s in (1, 2, 3)):
            i += 4
    assert last_word_idx is not None, "expected an H0 write in control shader"
    # Clear dst_half bit (bit 7) so the write lands in R0 instead of H0
    new_w0 = words[last_word_idx] & ~(1 << 7)
    swapped = fp_sources.unswap(new_w0)
    struct.pack_into(">I", mut, ucode_off + last_word_idx * 4, swapped)
    return bytes(mut)


def redirect_last_write(blob, half, reg, new_reg):
    """Send the last write of a register to another one of the same bank."""
    mut = bytearray(blob)
    ucode_off = struct.unpack_from(">I", mut, 28)[0]
    words = fp_sources.ucode_words(blob)
    last, i = None, 0
    for w, const, is_branch in walk_fp_insns(words):
        if not is_branch and not (w[0] >> 30) & 1 and ((w[0] >> 7) & 1, (w[0] >> 1) & 0x3F) == (half, reg):
            last = i
        i += 8 if const else 4
    assert last is not None, "expected a write of the register"
    new_w0 = (words[last] & ~(0x3F << 1)) | new_reg << 1
    struct.pack_into(">I", mut, ucode_off + last * 4, fp_sources.unswap(new_w0))
    return bytes(mut)


FEATURE_SHADERS = {
    "empty": "void main() {}",
    "r0_basic": """
        float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : COLOR {
            return a * b + float4(0.25, 0.5, 0.75, 1.0);
        }
    """,
    "h0_basic": """
        half4 main(half4 a : TEXCOORD0, half4 b : TEXCOORD1) : COLOR {
            return a + b;
        }
    """,
    "h0_two_writes": """
        half4 main(half3 a : TEXCOORD0, half b : TEXCOORD1) : COLOR {
            half4 r;
            r.xyz = a * (half)2.0;
            r.w = b;
            return r;
        }
    """,
    "mrt_float4": """
        struct Out {
            float4 c0 : COLOR0;
            float4 c1 : COLOR1;
            float4 c2 : COLOR2;
            float4 c3 : COLOR3;
        };
        Out main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) {
            Out o;
            o.c0 = a;
            o.c1 = b;
            o.c2 = a + b;
            o.c3 = a - b;
            return o;
        }
    """,
    "mrt_half4": """
        struct Out {
            half4 c0 : COLOR0;
            half4 c1 : COLOR1;
            half4 c2 : COLOR2;
        };
        Out main(half4 a : TEXCOORD0, half4 b : TEXCOORD1) {
            Out o;
            o.c0 = a;
            o.c1 = b;
            o.c2 = a + b;
            return o;
        }
    """,
    "depth_with_float4": """
        void main(float4 c : COLOR0, float d : TEXCOORD0,
                  out float4 oCol : COLOR, out float oDepth : DEPTH) {
            oCol = c;
            oDepth = d * 0.5;
        }
    """,
    "depth_with_half4": """
        void main(half4 c : COLOR0, float d : TEXCOORD0,
                  out half4 oCol : COLOR, out float oDepth : DEPTH) {
            oCol = c;
            oDepth = d;
        }
    """,
    "discard_kil": """
        float4 main(float4 c : TEXCOORD0) : COLOR {
            if (c.a < 0.5) discard;
            return c;
        }
    """,
    "texcoords_0_to_9": """
        float4 main(
            float4 t0 : TEXCOORD0, float4 t1 : TEXCOORD1, float4 t2 : TEXCOORD2,
            float4 t3 : TEXCOORD3, float4 t4 : TEXCOORD4, float4 t5 : TEXCOORD5,
            float4 t6 : TEXCOORD6, float4 t7 : TEXCOORD7, float4 t8 : TEXCOORD8,
            float4 t9 : TEXCOORD9) : COLOR {
            return t0 + t1 + t2 + t3 + t4 + t5 + t6 + t7 + t8 + t9;
        }
    """,
    "non_tc_inputs": """
        float4 main(float4 c0 : COLOR0, float4 c1 : COLOR1,
                    float fog : FOGC, float4 wp : WPOS, float f : FACE) : COLOR {
            return c0 + c1 + float4(fog, wp.x, f, 1.0);
        }
    """,
    "hw_loop": """
        uniform int n;
        float4 main(float4 a : TEXCOORD0) : COLOR {
            float4 acc = a;
            for (int i = 0; i < 40; i++) {
                if (i >= n) break;
                acc = acc * 0.9 + float4(0.1, 0.2, 0.3, 0.4);
            }
            return acc;
        }
    """,
}


def run_self_tests(compiler, work_dir):
    blobs = {}
    for name, src in FEATURE_SHADERS.items():
        blob = compile_fp(compiler, work_dir, "feat_" + name, src)
        res, _meta = check_fp_blob(blob, name, full_outputs=True)
        assert res is not None, "feature %s did not emit an FP container" % name
        bad = {k: v for k, v in res.items() if v}
        if bad:
            raise AssertionError("clean feature %s failed header check: %s" % (name, bad))
        blobs[name] = blob

    # Mutation controls: every check must reject a corrupted header or split-bank ucode
    mutations = [
        ("color0_h0_flag", mutate_subtype_bytes(blobs["r0_basic"], 19, [1]), "color0_h0"),
        ("color0_h0_split_bank", mutate_last_h0_write_to_r0(blobs["h0_two_writes"]), "color0_h0"),
        ("mrt_h0_flag", mutate_subtype_bytes(blobs["mrt_float4"], 19, [1]), "mrt_h0"),
        ("depth_replace_flag", mutate_subtype_bytes(blobs["depth_with_float4"], 20, [0]), "depth_replace"),
        ("depth_unreferenced", mark_unreferenced(blobs["depth_with_half4"], CG_DEPTH0), "depth_replace"),
        ("depth_unreferenced_no_replace", mutate_subtype_bytes(
            mark_unreferenced(blobs["depth_with_float4"], CG_DEPTH0), 20, [0]), "depth_replace"),
        ("register_count_zero", mutate_subtype_bytes(blobs["r0_basic"], 18, [0]), "register_count"),
        ("register_count_one", mutate_subtype_bytes(blobs["h0_two_writes"], 18, [1]), "register_count"),
        ("register_count_empty", mutate_subtype_bytes(blobs["empty"], 18, [0]), "register_count"),
        ("texcoords_mask_zero", mutate_subtype_bytes(blobs["r0_basic"], 12, [0, 0]), "texcoords_mask"),
        ("attr_mask_zero", mutate_subtype_bytes(blobs["r0_basic"], 4, [0, 0, 0, 0]), "attr_mask"),
        ("pixel_kill_spurious", mutate_subtype_bytes(blobs["r0_basic"], 21, [1]), "pixel_kill"),
        ("mrt_r2_never_written", redirect_last_write(blobs["mrt_float4"], 0, 2, 3), "mrt_h0"),
        ("mrt_h4_never_written", redirect_last_write(blobs["mrt_half4"], 1, 4, 6), "mrt_h0"),
        ("h0_w_never_written", redirect_last_write(blobs["h0_two_writes"], 1, 0, 1), "color0_h0"),
        ("color0_unreferenced", mark_unreferenced(blobs["r0_basic"], CG_COLOR0), "color0_h0"),
        ("color1_unreferenced", mark_unreferenced(blobs["mrt_half4"], CG_COLOR1), "mrt_h0"),
        ("instruction_count_bad", mutate_subtype_bytes(blobs["r0_basic"], 0, [0, 0, 0, 99]), "container"),
    ]
    for label, mblob, expect_key in mutations:
        res, _ = check_fp_blob(mblob, label, full_outputs=True)
        if not res or not res[expect_key]:
            raise AssertionError("mutation control %s was NOT caught on %s: %s" % (label, expect_key, res))
    return len(FEATURE_SHADERS), len(mutations)


def library_fragment_programs(data):
    """(offset, size) of every fragment program that a PSGL shader library
    declares: "PSGLSHDR", version, count, then for each state its mask, the two
    sizes, the vertex program and the fragment program."""
    if data[:8] != b"PSGLSHDR" or len(data) < 16:
        raise ValueError("not a PSGL shader library")
    pos, found = 16, []
    for _ in range(struct.unpack_from(">I", data, 12)[0]):
        if pos + 12 > len(data):
            raise ValueError("library ends inside a record")
        _mask, vp_size, fp_size = struct.unpack_from(">III", data, pos)
        found.append((pos + 12 + vp_size, fp_size))
        pos += 12 + vp_size + fp_size
    if pos != len(data):
        raise ValueError("the records end at %d, the library at %d" % (pos, len(data)))
    return found


def check_library(data, name):
    """Return (number of fragment programs, failures) of a PSGL shader library."""
    try:
        programs = library_fragment_programs(data)
    except ValueError as exc:
        return 0, [(name, {"container": [str(exc)]})]
    failures = []
    for index, (off, size) in enumerate(programs):
        label = "%s/fp_%d" % (name, index)
        res, _ = check_fp_blob(data[off:off + size], label)
        if res is None:
            res = {"container": ["not a fragment program"]}
        bad = {k: v for k, v in res.items() if v}
        if bad:
            failures.append((label, bad))
    return len(programs), failures


def collect_repo_fcg_and_ffp(compiler, repo_root, work_dir):
    checked = 0
    failures = []

    def need_some(what, before):
        # A source that yields nothing would make the test pass unseen.
        if checked == before:
            failures.append((what, {"container": ["no fragment container found"]}))

    # 1. All .fcg files in samples/ and sdk/libdbgfont/shaders/
    fcg_files = []
    for sub in ("samples", os.path.join("sdk", "libdbgfont", "shaders")):
        base = os.path.join(repo_root, sub)
        before = len(fcg_files)
        for root, dirs, fns in os.walk(base):
            dirs[:] = [d for d in dirs if d not in ("build", ".git")]
            for fn in sorted(fns):
                if fn.endswith(".fcg"):
                    fcg_files.append(os.path.join(root, fn))
        if len(fcg_files) == before:
            failures.append((sub, {"container": ["no .fcg file found"]}))

    for idx, fcg in enumerate(fcg_files):
        rel = os.path.relpath(fcg, repo_root).replace("\\", "/")
        out_fpo = os.path.join(work_dir, "repo_%03d.fpo" % idx)
        proc = subprocess.run(
            [compiler, "-p", "sce_fp_rsx", "-O1", "--emit-container", out_fpo, fcg],
            capture_output=True, text=True,
        )
        if proc.returncode != 0:
            failures.append((rel, {"compile": [proc.stderr.strip() or proc.stdout.strip()]}))
            continue
        with open(out_fpo, "rb") as fh:
            res, _ = check_fp_blob(fh.read(), rel)
        checked += 1
        bad = {k: v for k, v in res.items() if v} if res else {"container": ["not FP"]}
        if bad:
            failures.append((rel, bad))

    # 2. Shipped embedded libPSGL FPO byte arrays
    before = checked
    psgl_src = os.path.join(repo_root, "sdk", "libPSGL", "src")
    if os.path.isdir(psgl_src):
        for fn in sorted(os.listdir(psgl_src)):
            if not (fn.endswith("_fpo.h") or fn.endswith("_fpo.c")):
                continue
            hp = os.path.join(psgl_src, fn)
            rel = os.path.relpath(hp, repo_root).replace("\\", "/")
            with open(hp, encoding="utf-8", errors="ignore") as fh:
                m = re.search(r"\{([^}]+)\}", fh.read(), re.S)
            blob = bytes(int(h, 16) for h in re.findall(r"0x([0-9a-fA-F]{1,2})", m.group(1))) if m else b""
            res, _ = check_fp_blob(blob, rel)
            if res is None:
                res = {"container": ["not a fragment program"]}
            checked += 1
            bad = {k: v for k, v in res.items() if v}
            if bad:
                failures.append((rel, bad))

    need_some("libPSGL containers", before)

    # 3. PSGL FFP library shaders generated by --psgl-ffp-library
    for sample_name in ("hello-psgl-ffp-shaderlib", "hello-psgl-multitexture"):
        state_txt = os.path.join(repo_root, "samples", "toolchain", sample_name, "state.txt")
        before = checked
        out_bin = os.path.join(work_dir, sample_name + "_shaders.bin")
        proc = subprocess.run(
            [compiler, "--psgl-ffp-library", state_txt, "-o", out_bin],
            capture_output=True, text=True,
        )
        if proc.returncode != 0:
            failures.append((sample_name, {"ffp_gen": [proc.stderr.strip() or proc.stdout.strip()]}))
            continue
        with open(out_bin, "rb") as fh:
            data = fh.read()
        count, bad_programs = check_library(data, sample_name)
        checked += count
        failures.extend(bad_programs)
        # Control: another profile in any one of the programs is seen.
        for off, _size in library_fragment_programs(data) if count else ():
            damaged = bytearray(data)
            damaged[off + 3] ^= 1
            assert check_library(bytes(damaged), sample_name)[1], "a damaged library program passed"
        need_some(sample_name, before)

    return checked, failures


def run_check_mode(targets):
    paths = []
    found = {target: 0 for target in targets}
    for target in targets:
        if os.path.isdir(target):
            for root, _, fns in os.walk(target):
                for fn in sorted(fns):
                    if fn.endswith((".bin", ".fpo", ".fp")):
                        p = os.path.join(root, fn)
                        paths.append((target, os.path.relpath(p, target), p))
        else:
            paths.append((target, target, target))

    total_fp = 0
    mismatches = {k: [] for k in CHECKS}
    for target, name, path in paths:
        with open(path, "rb") as fh:
            blob = fh.read()
        res, meta = check_fp_blob(blob, name)
        if res is None:
            continue
        total_fp += 1
        found[target] += 1
        ic = meta["ic"] if meta else 999999
        for k in CHECKS:
            if res[k]:
                mismatches[k].append((name, ic, res[k]))

    any_bad = False
    print("fp-container-header-check: %d FP container(s) inspected" % total_fp)
    for target in targets:
        if not found[target]:
            any_bad = True
            print("  FAIL no fragment container in %s" % target)
    for k in CHECKS:
        ms = mismatches[k]
        if ms:
            any_bad = True
            ms.sort(key=lambda x: (x[1], x[0]))
            smallest = ms[0]
            print("  FAIL %-15s: %d / %d (smallest: %s -> %s)" % (
                k, len(ms), total_fp, smallest[0], smallest[2][0]))
        else:
            print("  PASS %-15s: 0 / %d" % (k, total_fp))
    return 1 if any_bad else 0


def main(argv):
    if len(argv) >= 2 and argv[1] == "--check":
        if len(argv) < 3:
            print("usage: fp_container_header_check.py --check <file-or-dir> [...]", file=sys.stderr)
            return 2
        return run_check_mode(argv[2:])

    if len(argv) < 2:
        print("usage: fp_container_header_check.py <compiler> [--repo-root <dir>]", file=sys.stderr)
        return 2

    compiler = argv[1]
    repo_root = os.path.abspath(os.path.join(HERE, "..", ".."))
    if len(argv) >= 4 and argv[2] == "--repo-root":
        repo_root = os.path.abspath(argv[3])

    work_dir = tempfile.mkdtemp(prefix="fp_hdr_check_")
    try:
        n_feat, n_mut = run_self_tests(compiler, work_dir)
        n_repo, failures = collect_repo_fcg_and_ffp(compiler, repo_root, work_dir)
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)

    if failures:
        for name, bad in failures:
            print("FAIL %s: %s" % (name, bad), file=sys.stderr)
        return 1

    print(
        "PASS: fp-container-header-check (%d feature shaders, %d mutation controls, "
        "%d repo/FFP FP containers)" % (n_feat, n_mut, n_repo)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
