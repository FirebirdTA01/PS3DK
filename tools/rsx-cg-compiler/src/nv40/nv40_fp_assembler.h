#ifndef RSX_CG_COMPILER_NV40_FP_ASSEMBLER_H
#define RSX_CG_COMPILER_NV40_FP_ASSEMBLER_H

/*
 * Minimal NV40 fragment-program assembler.
 *
 * Mirrors VpAssembler's contract but produces NV40 FP ucode.  Two
 * differences from the vertex side worth knowing about:
 *
 * 1.  Fragment ucode is stored HALFWORD-SWAPPED on disk relative to
 *     the NVFX_FP_OP_* bit layout.  This class keeps its internal
 *     buffer in *logical* form (matching nvfx_shader.h's NVFX_FP_OP_*
 *     defines) and applies the swap in `words()`.
 *
 * 2.  Inputs are read via a per-instruction INPUT_SRC field in hw[0]
 *     rather than per-source-slot register IDs.  An FP instruction
 *     can therefore have at most one INPUT-bank source.
 *
 * Field packing is ported from PSL1GHT cgcomp/source/compilerfp.cpp's
 * emit_insn / emit_dst / emit_src — the unconditional 0x7fc << 19 default
 * on hw[3] for any varying-input read is one notable difference.
 */

#include <cstddef>
#include <cstdint>
#include <vector>

struct nvfx_insn;

namespace nv40
{

class FpAssembler
{
public:
    // Emit one fragment-program instruction.  `opcode` is the raw
    // NVFX_FP_OP_OPCODE_* value (e.g. NVFX_FP_OP_OPCODE_MOV).
    void emit(const struct nvfx_insn& insn, uint8_t opcode);

    // Emit an RSX FENCBR instruction — opcode 0x3E, OUT_NONE = 1,
    // OUT_REG = 0x3F (sentinel bit pattern used by the established compiler
    // compiler), all source operands default.  Placed before any
    // instruction that reads an inline-const block to stall the
    // pipeline until the const is available.  Not in the NV40 opcode
    // header — verified from Established-compiler output.
    void emitFencbr();

    // An all-zero instruction (opcode NOP, every field zero).  The
    // established compiler emits exactly one of these, with PROGRAM_END stamped by
    // markEnd(), for a fragment program that has no effect at all.
    void emitNop();

    // FENCTR is the sibling fence form used before temp-register reads
    // in some scalar-function sequences.  It matches FENCBR's operand
    // fields but uses opcode 0x3D instead of 0x3E.
    void emitFenctr();

    // Append a 16-byte inline constant immediately after the most
    // recent instruction — matches the established compiler's layout for FP literal
    // consts.  Values are four fp32s in the caller's natural order
    // (value[0] is the X lane etc.); the on-disk halfword swap is
    // applied at words() like for instructions.
    void appendConstBlock(const float values[4]);

    // Write a uniform's COMPILED DEFAULT into the inline const block at
    // `constBlockByteOffset`.  The block is emitted zero-filled and a
    // runtime patch overwrites it; a uniform declared with an initialiser
    // has that initialiser as its value until something does (general-lowering-default).
    // Lanes beyond `count` stay zero, matching where a patch of the same
    // width writes.
    void setUniformConstBlock(uint32_t constBlockByteOffset,
                              const float* values, unsigned count);

    // Make the inline const block at `constBlockByteOffset` readable by a
    // runtime patch of a `cols`-wide uniform.
    //
    // The runtime writes a uniform by transferring cols WORDS, starting at
    // lane x, to every ucode offset the container parameter lists.  A
    // source that reads a lane at or beyond cols therefore reads a lane
    // the patch never writes: a scalar uniform consumed into y, z or w
    // read its own destination's lane and so stayed at whatever the
    // compiled block held - zero, for an unpatched uniform - no matter
    // what the application assigned.
    //
    // This is applied once over the offsets each parameter actually
    // recorded, rather than at the emit sites, because the rule belongs to
    // the PARAMETER and its patch width, not to any one instruction, and
    // the sites that build these sources are many and easy to add to.
    void clampUniformConstSwizzle(uint32_t constBlockByteOffset,
                                  unsigned cols);

    // Stamp the NVFX_FP_OP_PROGRAM_END bit on the most recent
    // *instruction* (not a const block).  Must be called exactly
    // once after the whole program is emitted.
    void markEnd();

    // A raw 128-bit instruction in LOGICAL form (the FP loop / break
    // encodings have no nvfx_insn spelling).  Returns its first word index.
    size_t emitRaw(uint32_t hw0, uint32_t hw1, uint32_t hw2, uint32_t hw3);
    void   patchWord(size_t index, uint32_t value) { logicalWords_[index] = value; }
    size_t wordCount() const { return logicalWords_.size(); }
    uint32_t word(size_t index) const { return logicalWords_[index]; }
    // Instructions alone: every entry is four words, and an inline constant
    // block is data that follows the instruction reading it.
    size_t instructionCount() const { return logicalWords_.size() / 4 - constBlocks_; }

    // Returns the ucode in on-disk halfword-swapped form (matches
    // the established compiler output and what RSX expects in the .fpo blob).
    std::vector<uint32_t> words() const;

    int      numTempRegs()     const { return numTempRegs_; }
    bool     empty()           const { return logicalWords_.empty(); }
    // A source operand whose register type the encoder does not model
    // (NVFXSR_OUTPUT, IMM, RELOCATED, SAMPLER, ADDRESS) reached the
    // encoder's default case.  The assembler cannot fix that - only a
    // lowering can name the value - so it RECORDS the refusal and the
    // caller must refuse to emit the program.
    bool     sourceRefused()   const { return sourceRefused_; }
    // Current buffer size in bytes — used by the lowering pass to
    // record CgBinaryEmbeddedConstant ucode offsets just before
    // calling appendConstBlock().
    uint32_t currentByteSize() const
    { return static_cast<uint32_t>(logicalWords_.size() * 4u); }

private:
    // Logical bit layout (matches NVFX_FP_OP_* shifts/masks).
    // 4 u32 per instruction-or-const-block; the disk swap happens
    // in words() for both.
    std::vector<uint32_t> logicalWords_;
    bool                  sourceRefused_ = false;

    // Offset of the most recent *instruction* (not const block).
    // markEnd() stamps PROGRAM_END here, so inline const blocks that
    // happen to be the last entry in logicalWords_ don't get
    // corrupted.
    size_t lastInstrOffset_ = 0;
    size_t constBlocks_ = 0;
    bool   hasInstruction_  = false;

    // R0 is implicitly reserved for result.color, so the live count
    // starts at 1 even if no temp is explicitly written.
    int numTempRegs_ = 1;

    void emitDst(const struct nvfx_insn& insn, uint32_t* hw);
    void emitSrc(const struct nvfx_insn& insn, int pos, uint32_t* hw);
};

}  // namespace nv40

#endif  /* RSX_CG_COMPILER_NV40_FP_ASSEMBLER_H */
