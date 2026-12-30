// The source-register encoders refuse an unmodelled register type instead
// of encoding it as a legal one.  Three encoders changed: FpAssembler::emit,
// VpAssembler::emit, VpAssembler::emitCoIssued.  This test feeds each one
// an instruction whose source has each of the five bad types (OUTPUT, IMM,
// RELOCATED, SAMPLER, ADDRESS) in each source position 0, 1, 2 alone, with
// the other sources NONE, and checks the refusal.
#include "nv40/nv40_fp_assembler.h"
#include "nv40/nv40_vp_assembler.h"
#include "nv40/nvfx_shader.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

static void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

static const s8 BAD_TYPES[] = {
    NVFXSR_OUTPUT, NVFXSR_IMM, NVFXSR_RELOCATED,
    NVFXSR_SAMPLER, NVFXSR_ADDRESS
};
static const char* BAD_NAMES[] = {
    "OUTPUT", "IMM", "RELOCATED", "SAMPLER", "ADDRESS"
};
static const int NUM_BAD = 5;

// Build an instruction with three sources; pos has the bad type, others NONE.
// dstIndex is the destination temp register index.
static struct nvfx_insn makeInsn(s8 badType, int pos, int dstIndex = 0) {
    struct nvfx_reg dst = { NVFXSR_TEMP, dstIndex, 0 };
    struct nvfx_src src;
    std::memset(&src, 0, sizeof(src));
    src.reg.type = NVFXSR_NONE;
    src.reg.index = 0;
    src.reg.is_fp16 = 0;
    struct nvfx_src s[3] = { src, src, src };
    s[pos].reg.type = badType;
    return nvfx_insn(0, 0, 0, 0, dst, 0xF, s[0], s[1], s[2]);
}

// FP: MAD (0x04) reads all three source positions.
static void testFP() {
    for (int t = 0; t < NUM_BAD; t++) {
        for (int pos = 0; pos < 3; pos++) {
            nv40::FpAssembler fp;
            struct nvfx_insn insn = makeInsn(BAD_TYPES[t], pos);
            fp.emit(insn, NVFX_FP_OP_OPCODE_MAD);
            require(fp.sourceRefused(),
                    std::string("FP emit: bad type ") + BAD_NAMES[t] +
                    " at position " + std::to_string(pos) + " must refuse");
        }
    }
    // Legal types do not refuse, at every position.
    for (s8 t : { (s8)NVFXSR_NONE, (s8)NVFXSR_INPUT,
                  (s8)NVFXSR_TEMP, (s8)NVFXSR_CONST }) {
        for (int pos = 0; pos < 3; pos++) {
            nv40::FpAssembler fp;
            struct nvfx_insn insn = makeInsn(t, pos);
            fp.emit(insn, NVFX_FP_OP_OPCODE_MAD);
            require(!fp.sourceRefused(),
                    std::string("FP emit: legal type ") + std::to_string(t) +
                    " at position " + std::to_string(pos) + " must not refuse");
        }
    }
    // Bad-then-good: the flag stays set after a legal instruction.
    {
        nv40::FpAssembler fp;
        fp.emit(makeInsn(NVFXSR_IMM, 0), NVFX_FP_OP_OPCODE_MAD);
        fp.emit(makeInsn(NVFXSR_TEMP, 0), NVFX_FP_OP_OPCODE_MAD);
        require(fp.sourceRefused(),
                "FP emit: flag must stay set after bad-then-good");
    }
    // Good-then-bad: the flag is set by the bad instruction.
    {
        nv40::FpAssembler fp;
        fp.emit(makeInsn(NVFXSR_TEMP, 0), NVFX_FP_OP_OPCODE_MAD);
        fp.emit(makeInsn(NVFXSR_IMM, 0), NVFX_FP_OP_OPCODE_MAD);
        require(fp.sourceRefused(),
                "FP emit: flag must be set by good-then-bad");
    }
}

// VP emit: MAD (slot VEC, op 0x04) reads all three source positions.
static void testVPEmit() {
    const uint8_t opcode = (NVFX_VP_INST_SLOT_VEC << 7) | NVFX_VP_INST_VEC_OP_MAD;
    for (int t = 0; t < NUM_BAD; t++) {
        for (int pos = 0; pos < 3; pos++) {
            nv40::VpAssembler vp;
            struct nvfx_insn insn = makeInsn(BAD_TYPES[t], pos);
            vp.emit(insn, opcode);
            require(vp.sourceRefused(),
                    std::string("VP emit: bad type ") + BAD_NAMES[t] +
                    " at position " + std::to_string(pos) + " must refuse");
        }
    }
    for (s8 t : { (s8)NVFXSR_NONE, (s8)NVFXSR_INPUT,
                  (s8)NVFXSR_TEMP, (s8)NVFXSR_CONST }) {
        for (int pos = 0; pos < 3; pos++) {
            nv40::VpAssembler vp;
            struct nvfx_insn insn = makeInsn(t, pos);
            vp.emit(insn, opcode);
            require(!vp.sourceRefused(),
                    std::string("VP emit: legal type ") + std::to_string(t) +
                    " at position " + std::to_string(pos) + " must not refuse");
        }
    }
    // Bad-then-good.
    {
        nv40::VpAssembler vp;
        vp.emit(makeInsn(NVFXSR_IMM, 0), opcode);
        vp.emit(makeInsn(NVFXSR_TEMP, 0), opcode);
        require(vp.sourceRefused(),
                "VP emit: flag must stay set after bad-then-good");
    }
    // Good-then-bad.
    {
        nv40::VpAssembler vp;
        vp.emit(makeInsn(NVFXSR_TEMP, 0), opcode);
        vp.emit(makeInsn(NVFXSR_IMM, 0), opcode);
        require(vp.sourceRefused(),
                "VP emit: flag must be set by good-then-bad");
    }
}

// VP emitCoIssued: asserts vecInsn.src[2] == NONE and scaInsn.src[1/2] == NONE.
// Uses vec MUL (two sources) and different TEMP destinations for vec and sca.
static void testVPCoIssued() {
    const uint8_t vecOp = (NVFX_VP_INST_SLOT_VEC << 7) | NVFX_VP_INST_VEC_OP_MUL;
    const uint8_t scaOp = (NVFX_VP_INST_SLOT_SCA << 7) | NVFX_VP_INST_SCA_OP_RCP;
    for (int t = 0; t < NUM_BAD; t++) {
        // vecInsn.src[0] bad, src[1] bad (two positions the co-issued path reads).
        for (int pos : {0, 1}) {
            nv40::VpAssembler vp;
            struct nvfx_insn vec = makeInsn(BAD_TYPES[t], pos, 0);
            struct nvfx_insn sca = makeInsn(NVFXSR_NONE, 0, 5);
            vp.emitCoIssued(vec, vecOp, sca, scaOp);
            require(vp.sourceRefused(),
                    std::string("VP coIssued: bad type ") + BAD_NAMES[t] +
                    " in vec src[" + std::to_string(pos) + "] must refuse");
        }
        // scaInsn.src[0] bad (the only position the assert allows).
        {
            nv40::VpAssembler vp;
            struct nvfx_insn vec = makeInsn(NVFXSR_NONE, 0, 0);
            struct nvfx_insn sca = makeInsn(BAD_TYPES[t], 0, 5);
            vp.emitCoIssued(vec, vecOp, sca, scaOp);
            require(vp.sourceRefused(),
                    std::string("VP coIssued: bad type ") + BAD_NAMES[t] +
                    " in sca src[0] must refuse");
        }
    }
    // Legal types do not refuse.
    for (s8 t : { (s8)NVFXSR_NONE, (s8)NVFXSR_INPUT,
                  (s8)NVFXSR_TEMP, (s8)NVFXSR_CONST }) {
        // vec src[0] legal, sca src[0] NONE.
        {
            nv40::VpAssembler vp;
            vp.emitCoIssued(makeInsn(t, 0, 0), vecOp, makeInsn(NVFXSR_NONE, 0, 5), scaOp);
            require(!vp.sourceRefused(),
                    std::string("VP coIssued: legal type ") + std::to_string(t) +
                    " in vec src[0] must not refuse");
        }
        // vec src[1] legal, sca src[0] NONE.
        {
            nv40::VpAssembler vp;
            vp.emitCoIssued(makeInsn(t, 1, 0), vecOp, makeInsn(NVFXSR_NONE, 0, 5), scaOp);
            require(!vp.sourceRefused(),
                    std::string("VP coIssued: legal type ") + std::to_string(t) +
                    " in vec src[1] must not refuse");
        }
        // sca src[0] legal, vec src[0] NONE.
        {
            nv40::VpAssembler vp;
            vp.emitCoIssued(makeInsn(NVFXSR_NONE, 0, 0), vecOp, makeInsn(t, 0, 5), scaOp);
            require(!vp.sourceRefused(),
                    std::string("VP coIssued: legal type ") + std::to_string(t) +
                    " in sca src[0] must not refuse");
        }
    }
    // Bad-then-good: the flag stays set after a legal co-issued pair.
    {
        nv40::VpAssembler vp;
        vp.emitCoIssued(makeInsn(NVFXSR_IMM, 0, 0), vecOp, makeInsn(NVFXSR_NONE, 0, 5), scaOp);
        vp.emitCoIssued(makeInsn(NVFXSR_TEMP, 0, 0), vecOp, makeInsn(NVFXSR_NONE, 0, 5), scaOp);
        require(vp.sourceRefused(),
                "VP coIssued: flag must stay set after bad-then-good");
    }
    // Good-then-bad: the flag is set by the bad pair.
    {
        nv40::VpAssembler vp;
        vp.emitCoIssued(makeInsn(NVFXSR_TEMP, 0, 0), vecOp, makeInsn(NVFXSR_NONE, 0, 5), scaOp);
        vp.emitCoIssued(makeInsn(NVFXSR_IMM, 0, 0), vecOp, makeInsn(NVFXSR_NONE, 0, 5), scaOp);
        require(vp.sourceRefused(),
                "VP coIssued: flag must be set by good-then-bad");
    }
}

int main() {
    try {
        testFP();
        testVPEmit();
        testVPCoIssued();
        std::printf("source-encoder-refusal: all checks passed\n");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
    return 0;
}
