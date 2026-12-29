/*
 * Register assignment over a finished NV40 fragment program.
 *
 * The allocator in nv40_general_lowering.cpp gives each value a register while
 * it still works on virtual instructions, and packs scalars only with other
 * scalars.  This step looks at the emitted words, follows each value from its
 * writes to its reads, and places all values again.
 *
 * What the hardware allows, and how each rule is known.  "Counted" means: over
 * the 971 fragment programs of the fixed and the community set that the
 * established compiler accepts and the count could read, the form is in its
 * output that often.  What is not in this list is not moved.
 *
 *  - A write may leave the other lanes of its register alone, also when three
 *    of them are live.  Counted: 6823 arithmetic, 2838 scalar operations and
 *    56 texture fetches write one lane beside three live ones.
 *  - A componentwise operation writes any lane; its sources are read through
 *    the swizzle entry of that lane.  Known from the encoding and counted.
 *  - DP2 DP3 DP4 DP2A and RCP RSQ EX2 LG2 SIN COS give their one result to any
 *    lane, with the sources unchanged.  Counted with a mask without x: 2480
 *    dots, 476 RCP, 56 RSQ, 2072 EX2, 1879 LG2, 439 SIN, 75 COS.
 *  - DIV and DIVSQR divide lane by lane (first source through the swizzle entry
 *    of the lane) by lane x of the second source.  Counted: 467 and 207
 *    without x.
 *  - The results of TEX TXP TXB TXL TXD, NRM, DST, LIT and the packing and
 *    unpacking operations have a meaning per lane: they keep their lanes and only change
 *    the register.  DDX and DDY keep them too, because no other form was seen.
 *  - How many lanes a fetch reads of its coordinate depends on the texture,
 *    which the words do not say: all four are kept together.
 *  - H(2k) and H(2k+1) are the two halves of R(k).  The halves are independent
 *    of each other (counted: 6288 writes of one half while the other is live).
 *    Two lanes of a half lie in one lane of R(k): H(2k).xy in x, H(2k).zw in y,
 *    H(2k+1).xy in z, H(2k+1).zw in w.  Counted in 329 programs without a
 *    branch: a lane of R(k) is read after a write of a half, or the other way
 *    round, 10487 times outside these pairs and never inside one.  Left out of
 *    the count are 2270 plain copies of a register onto itself: 569 of 616
 *    lanes of them that hold half values are read as halves next, none as a
 *    full value.  A program that reads through the overlap is left alone.
 *  - Colour leaves in R0 R2 R3 R4 or H0 H4 H6 H8 and depth in R1.z: a value
 *    that the program ends with keeps its register and lane.
 *  - A write of the condition code writes the lanes of its mask, and a later
 *    test reads them: such a write keeps its lanes.  KIL reads only the
 *    condition code.
 *  - A conditional write leaves the old value in place where the test fails, so
 *    both belong to one value here.  With one test lane for all it may change
 *    its lane (counted: 660 without x); with a test per lane it may not.
 *  - All sources are read before the result is written, so a result may take
 *    the register of a source that ends there (counted: 23194).  A select is
 *    three instructions in the finished program and needs no rule of its own:
 *    its early write is followed here like any other.
 *  - LOOP, BRK and IF are followed as edges, so a value that reaches the next
 *    iteration is live through the loop, and the two parts of an IF may use one
 *    register for different values.  Any other branch: left alone.  The steps
 *    that take instructions out leave a program with an IF alone.
 *  - Register indices, also of half registers, stay below 48, the limit of the
 *    allocator.  The declared count is the highest register plus one, at
 *    least two.
 *
 * Every decision goes by instruction and register order; no hash table is
 * used, so the result is the same on every host.
 */

#include "nv40_fp_reassign.h"

#include "nvfx_shader.h"

#include <algorithm>
#include <cstdio>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <numeric>

namespace nv40::detail
{
namespace
{

enum class Lanes { Componentwise, Dot, Scalar, Divide, Fixed };

struct OpInfo
{
    int arity = -1;                      // -1: not known here
    Lanes lanes = Lanes::Fixed;
    std::array<int, 3> reads{};          // lanes of each source, 0: as the mask
    bool optional = false;               // a source lane may be one nobody wrote
};

// TEX TXP TXD TXL TXB
bool readsTexture(unsigned op) { return op == 0x17 || op == 0x18 || op == 0x19 || op == 0x2F || op == 0x31; }

OpInfo opInfo(unsigned op)
{
    switch (op) {
    case 0x00: case 0x12: case 0x3D: case 0x3E: return {0};            // NOP KIL FENCTR FENCBR
    case 0x01: case 0x10: case 0x11: return {1, Lanes::Componentwise}; // MOV FRC FLR
    case 0x02: case 0x03: case 0x08: case 0x09:                        // MUL ADD MIN MAX
    case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:  // SLT SGE SLE SGT SNE SEQ
        return {2, Lanes::Componentwise};
    case 0x04: return {3, Lanes::Componentwise};                       // MAD
    case 0x05: return {2, Lanes::Dot, {0x7, 0x7, 0}};                  // DP3
    case 0x06: return {2, Lanes::Dot, {0xF, 0xF, 0}};                  // DP4
    case 0x38: return {2, Lanes::Dot, {0x3, 0x3, 0}};                  // DP2
    case 0x2E: return {3, Lanes::Dot, {0x3, 0x3, 0x1}};                // DP2A
    case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x22: case 0x23:  // RCP RSQ EX2 LG2 COS SIN
        return {1, Lanes::Scalar, {0x1, 0, 0}};
    case 0x3A: case 0x3B: return {2, Lanes::Divide, {0, 0x1, 0}};      // DIV DIVSQR
    case 0x15: case 0x16: return {1, Lanes::Fixed};                    // DDX DDY
    case 0x39: return {1, Lanes::Fixed, {0x7, 0, 0}};                  // NRM
    case 0x17: case 0x18: return {1, Lanes::Fixed, {0xF, 0, 0}, true}; // TEX TXP
    case 0x2F: case 0x31: return {2, Lanes::Fixed, {0xF, 0x1, 0}, true}; // TXL TXB
    case 0x19: return {3, Lanes::Fixed, {0xF, 0xF, 0xF}, true};        // TXD
    case 0x07: return {2, Lanes::Fixed, {0xF, 0xF, 0}, true};          // DST
    case 0x3C: return {1, Lanes::Fixed, {0xF, 0, 0}, true};            // LIT
    case 0x13: case 0x27: return {1, Lanes::Fixed, {0xF, 0, 0}, true}; // PK4B PK4UB
    case 0x24: case 0x29: return {1, Lanes::Fixed, {0x3, 0, 0}, true}; // PK2H PK2US
    case 0x14: case 0x25: case 0x28: case 0x2A:                        // UP4B UP2H UP4UB UP2US
        return {1, Lanes::Fixed, {0x1, 0, 0}};
    default: return {};
    }
}

constexpr int kRegs = 64;                // what the field can name
constexpr int kCells = 2 * kRegs * 4;    // R lanes, then H lanes
constexpr int kIndexLimit = 48;
constexpr int kPlaceRounds = 60;
int cellOf(bool half, int reg, int lane) { return (half ? kRegs * 4 : 0) + reg * 4 + lane; }

// The lane of the full register that a lane of a half register lies in, and
// the two lanes of a half register that lie in a lane of a full one (-1 when
// there are no such registers).
int cellAround(int reg, int lane) { return cellOf(false, reg / 2, 2 * (reg & 1) + lane / 2); }
std::array<int, 2> cellsInside(int reg, int lane)
{
    const int half = 2 * reg + lane / 2;
    if (2 * reg + 1 >= kRegs) return {{-1, -1}};
    return {{cellOf(true, half, 2 * (lane & 1)), cellOf(true, half, 2 * (lane & 1) + 1)}};
}
bool cellHalf(int cell) { return cell >= kRegs * 4; }
int cellReg(int cell) { return (cell % (kRegs * 4)) / 4; }

uint32_t halfswap(uint32_t w) { return (w >> 16) | (w << 16); }
int swizzleOf(uint32_t src, int lane) { return (src >> (NVFX_FP_REG_SWZ_X_SHIFT + 2 * lane)) & 3; }
void setSwizzle(uint32_t& src, int lane, int from)
{
    const int shift = NVFX_FP_REG_SWZ_X_SHIFT + 2 * lane;
    src = (src & ~(3u << shift)) | (static_cast<uint32_t>(from) << shift);
}

struct Instr
{
    size_t word = 0;
    unsigned op = 0;
    OpInfo info;
    bool writes = false, half = false, conditional = false;
    int reg = 0, mask = 0;
    std::vector<int> succ;               // points: the instruction that runs next
    std::array<std::vector<int>, 3> reads;   // cells each temp source needs
    std::array<int, 3> value{{-1, -1, -1}};  // a write that reaches the source
};

using Bits = std::vector<uint64_t>;
void setBit(Bits& b, int i) { b[static_cast<size_t>(i) / 64] |= uint64_t{1} << (i % 64); }
bool meets(const Bits& a, const Bits& b)
{
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] & b[i]) return true;
    return false;
}
void merge(Bits& a, const Bits& b)
{
    for (size_t i = 0; i < a.size(); ++i) a[i] |= b[i];
}

class Reassign
{
public:
    Reassign(const std::vector<uint32_t>& disk, const FpAttributes& attrs) : attrs_(attrs)
    {
        words_.reserve(disk.size());
        for (uint32_t w : disk) words_.push_back(halfswap(w));
    }

    std::optional<FpReassigned> run()
    {
        if (!decode() || !followWrites() || !followReads()) return std::nullopt;
        collectValues();
        std::vector<Place> best;
        int bestCount = attrs_.registerCount;
        const auto tryPlaces = [&] {
            const int before = bestCount;
            for (int order = 0; order < 6; ++order) {
                // Values of two and three lanes change lanes only when the program
                // stays above the count from which registers cost time.
                if (order == 3 && fpRegisterTime(bestCount) <= 1000) break;
                std::vector<Place> places;
                const int count = place(order, places);
                if (count > 0 && count < bestCount) { bestCount = count; best = std::move(places); }
            }
            placeAgain(best, bestCount);
            return bestCount < before;
        };
        tryPlaces();
        const int countInFull = bestCount;
        // Then with the small whole numbers in half registers, when that takes
        // fewer.  For the tests: RSX_FP_SMALL_HALF=0 leaves this out.
        const char* small = std::getenv("RSX_FP_SMALL_HALF");
        if (!(small && small[0] == '0')) {
            const std::vector<int> moved = smallNumbers();
            for (int v : moved) values_[static_cast<size_t>(v)].half = true;
            if (!moved.empty() && !tryPlaces())
                for (int v : moved) values_[static_cast<size_t>(v)].half = false;
        }
        if (best.empty()) return std::nullopt;
        auto out = rewrite(best, bestCount);
        if (out) out->countInFull = countInFull;
        return out;
    }

private:
    struct Value
    {
        int root = 0;
        bool half = false, pinned = false, laneFree = true;
        int first = 0;
        int reg = 0;                     // today's register
        std::array<Bits, 4> at;          // points where each lane is taken
        int lanes = 0;
        size_t size = 0;
    };

    struct Place
    {
        int reg = -1;
        std::array<int, 4> lane{{0, 1, 2, 3}};   // the new lane of each lane the value has
        bool same = true;                        // every lane stays
    };

    const FpAttributes& attrs_;
    std::vector<uint32_t> words_;
    std::vector<Instr> code_;
    bool hasIf_ = false;
    std::vector<int> parent_;
    // Per point and cell, the writes that can have put the value there.
    // Sorted, so two sets compare; kClobbered: its other half was written.
    static constexpr int kClobbered = -2;
    // Equal sets have one number, so that a point is copied and compared fast;
    // number 0 is the empty set.
    using Reach = std::vector<int>;
    std::vector<Reach> reach_;
    std::vector<std::vector<int>> sets_;
    std::map<std::vector<int>, int> setNumber_;
    std::map<std::pair<int, int>, int> setWith_;   // a set and one write more
    const std::vector<int>& writesAt(int point, int cell) const
    {
        return sets_[static_cast<size_t>(reach_[static_cast<size_t>(point)][static_cast<size_t>(cell)])];
    }
    int numberOf(std::vector<int> set)
    {
        const auto [at, isNew] = setNumber_.emplace(set, static_cast<int>(sets_.size()));
        if (isNew) sets_.push_back(std::move(set));
        return at->second;
    }
    std::vector<std::vector<char>> live_;
    std::vector<Value> values_;
    std::vector<int> valueOfRoot_;

    int find(int a) { while (parent_[a] != a) a = parent_[a] = parent_[parent_[a]]; return a; }
    void join(int a, int b) { a = find(a); b = find(b); if (a != b) parent_[std::max(a, b)] = std::min(a, b); }

    bool decode()
    {
        std::vector<int> atWord(words_.size() + 1, -1);
        for (size_t w = 0; w + 4 <= words_.size();) {
            Instr in;
            in.word = w;
            const uint32_t* hw = &words_[w];
            atWord[w] = static_cast<int>(code_.size());
            in.op = (hw[0] >> NVFX_FP_OP_OPCODE_SHIFT) & 0x3F;
            bool constant = false;
            if (!(hw[2] >> 31))
                for (int s = 1; s <= 3; ++s)
                    constant |= (hw[s] & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT == NVFX_FP_REG_TYPE_CONST;
            code_.push_back(std::move(in));
            w += constant ? 8 : 4;
            if (w > words_.size()) return false;
            if (w == words_.size()) atWord[w] = static_cast<int>(code_.size());
        }
        const int n = static_cast<int>(code_.size());
        if (n == 0 || atWord[words_.size()] != n) return false;
        std::vector<std::pair<int, int>> loops;
        std::vector<std::array<int, 3>> ifs;       // the IF, its ELSE part, its end
        for (int i = 0; i < n; ++i) {
            Instr& in = code_[i];
            const uint32_t* hw = &words_[in.word];
            in.succ.push_back(i + 1);
            if (hw[2] >> 31) {
                const uint32_t target = hw[3] & 0x7FFFFFFFu;
                if (in.op == 0x03) {     // LOOP
                    // A loop of no pass would need an edge around its body.
                    if ((hw[2] & NV40_FP_OP_LOOP_COUNT_MASK) == 0) return false;
                    if (target >= words_.size() || atWord[target] <= i + 1) return false;
                    loops.push_back({i, atWord[target]});
                } else if (in.op == 0x02) {   // IF
                    const uint32_t other = hw[2] & 0x7FFFFFFFu;
                    if (target >= words_.size() || other > target || atWord[other] <= i + 1 || atWord[target] < 0)
                        return false;
                    ifs.push_back({i, atWord[other], atWord[target]});
                } else if (in.op != 0x00) {
                    return false;
                }
                in.info.arity = 0;
                continue;
            }
            in.info = opInfo(in.op);
            if (in.info.arity < 0) return false;
            in.mask = (hw[0] >> NVFX_FP_OP_OUTMASK_SHIFT) & 0xF;
            in.reg = (hw[0] >> NVFX_FP_OP_OUT_REG_SHIFT) & 0x3F;
            in.half = (hw[0] & NVFX_FP_OP_OUT_REG_HALF) != 0;
            in.conditional = ((hw[1] >> NVFX_FP_OP_COND_SHIFT) & 7) != NVFX_FP_OP_COND_TR;
            in.writes = !(hw[0] & NV40_FP_OP_OUT_NONE) && in.op != 0 && in.op != 0x12 && in.mask != 0;
            for (int s = 0; s < in.info.arity; ++s) {
                const uint32_t src = hw[s + 1];
                if ((src & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT != NVFX_FP_REG_TYPE_TEMP) continue;
                const int lanes = in.info.reads[s] ? in.info.reads[s] : in.mask;
                const int reg = (src >> NVFX_FP_REG_SRC_SHIFT) & 0x3F;
                for (int l = 0; l < 4; ++l)
                    if (lanes & (1 << l))
                        in.reads[s].push_back(cellOf((src & NVFX_FP_REG_SRC_HALF) != 0, reg, swizzleOf(src, l)));
                std::sort(in.reads[s].begin(), in.reads[s].end());
                in.reads[s].erase(std::unique(in.reads[s].begin(), in.reads[s].end()), in.reads[s].end());
            }
        }
        for (int i = 0; i < n; ++i) {
            if (!(words_[code_[i].word + 2] >> 31) || code_[i].op != 0x00) continue;
            int end = -1;                // BRK leaves the innermost loop
            for (const auto& [a, e] : loops)
                if (a < i && i < e && (end < 0 || e <= end)) end = e;
            if (end < 0) return false;
            code_[i].succ.push_back(end);
        }
        for (const auto& [a, e] : loops)
            code_[e - 1].succ.push_back(a + 1);
        hasIf_ = !ifs.empty();
        if (hasIf_ && !loops.empty()) return false;   // not written by this compiler
        for (const auto& [a, other, end] : ifs) {
            code_[a].succ.push_back(other);
            if (other == end) continue;
            // The first part ends in front of the second one and goes on at the
            // end.  Another branch that lands there would go on with it.
            for (const auto& [b, otherB, endB] : ifs)
                if (b != a && (otherB == other || endB == other)) return false;
            if (words_[code_[other - 1].word + 2] >> 31) return false;
            code_[other - 1].succ = {end};
        }
        for (Instr& in : code_) {
            std::sort(in.succ.begin(), in.succ.end());
            in.succ.erase(std::unique(in.succ.begin(), in.succ.end()), in.succ.end());
        }
        return true;
    }

    // Forward: which writes reach each point.
    bool followWrites()
    {
        const int n = static_cast<int>(code_.size());
        sets_.clear();
        setNumber_.clear();
        setWith_.clear();
        numberOf({});
        reach_.assign(n + 1, Reach(kCells, 0));
        std::vector<char> seen(n + 1, 0);
        seen[0] = 1;
        for (bool changed = true; changed;) {
            changed = false;
            for (int i = 0; i < n; ++i) {
                if (!seen[i]) continue;
                Reach out = reach_[i];
                const Instr& in = code_[i];
                if (in.writes) {
                    for (int l = 0; l < 4; ++l) {
                        if (!(in.mask & (1 << l))) continue;
                        if (in.half) clobber(out, cellAround(in.reg, l));
                        else for (int c : cellsInside(in.reg, l)) clobber(out, c);
                        auto& cell = out[cellOf(in.half, in.reg, l)];
                        if (!in.conditional) cell = 0;
                        insert(cell, i);
                    }
                }
                for (int s : in.succ) {
                    if (!seen[s]) { seen[s] = 1; reach_[s] = out; changed = true; continue; }
                    for (int c = 0; c < kCells; ++c)
                        if (out[c] != reach_[s][c])
                            for (int d : std::vector<int>(sets_[static_cast<size_t>(out[c])]))
                                changed |= insert(reach_[s][c], d);
                }
            }
            if (!hasBackEdge()) break;
        }
        return seen[n] != 0;
    }
    bool hasBackEdge() const
    {
        for (size_t i = 0; i < code_.size(); ++i)
            if (code_[i].succ.front() <= static_cast<int>(i)) return true;
        return false;
    }
    bool insert(int& set, int d)
    {
        const auto [at, isNew] = setWith_.emplace(std::make_pair(set, d), 0);
        if (isNew) {
            std::vector<int> with = sets_[static_cast<size_t>(set)];
            const auto place = std::lower_bound(with.begin(), with.end(), d);
            if (place == with.end() || *place != d) with.insert(place, d);
            at->second = numberOf(std::move(with));
        }
        const bool grew = at->second != set;
        set = at->second;
        return grew;
    }
    void clobber(Reach& out, int c)
    {
        if (c >= 0 && out[static_cast<size_t>(c)] != 0) out[static_cast<size_t>(c)] = numberOf({kClobbered});
    }

    // Backward: where each cell is still needed, and which writes one read
    // ties together.
    bool followReads()
    {
        const int n = static_cast<int>(code_.size());
        parent_.resize(n);
        std::iota(parent_.begin(), parent_.end(), 0);
        for (int i = 0; i < n; ++i)
            for (int s = 0; s < 3; ++s) {
                auto& need = code_[i].reads[s];
                std::vector<int> kept;
                for (int c : need) {
                    const auto& from = writesAt(i, c);
                    if (from.empty() || from.front() == kClobbered) {
                        if (code_[i].info.optional) continue;
                        return false;
                    }
                    kept.push_back(c);
                    for (int d : from) {
                        if (code_[i].value[s] < 0) code_[i].value[s] = d;
                        join(d, code_[i].value[s]);
                    }
                }
                need = std::move(kept);
            }
        live_.assign(n + 1, std::vector<char>(kCells, 0));
        for (const FpOutputRegister& o : attrs_.outputRegisters)
            for (int l = 0; l < 4; ++l) {
                const int c = cellOf(o.half, o.reg, l);
                if (!(o.lanes & (1 << l)) || writesAt(n, c).empty()) continue;
                if (writesAt(n, c).front() == kClobbered) return false;
                live_[n][c] = 1;
                // A conditional write leaves the one before it in place: both
                // are the output, so they are one value, as for a read.
                for (int d : writesAt(n, c)) join(d, writesAt(n, c).front());
            }
        for (bool changed = true; changed;) {
            changed = false;
            for (int i = n - 1; i >= 0; --i) {
                std::vector<char> now(kCells, 0);
                for (int s : code_[i].succ)
                    for (int c = 0; c < kCells; ++c) now[c] |= live_[s][c];
                if (code_[i].writes && !code_[i].conditional)
                    for (int l = 0; l < 4; ++l)
                        if (code_[i].mask & (1 << l)) now[cellOf(code_[i].half, code_[i].reg, l)] = 0;
                for (const auto& need : code_[i].reads)
                    for (int c : need) now[c] = 1;
                if (now != live_[i]) { live_[i] = std::move(now); changed = true; }
            }
            if (!hasBackEdge()) break;
        }
        // A cell needed at the start is read before it is written on some path.
        return std::none_of(live_[0].begin(), live_[0].end(), [](char c) { return c != 0; });
    }

    bool laneFree(const Instr& in) const
    {
        const uint32_t* hw = &words_[in.word];
        if (in.info.lanes == Lanes::Fixed || (hw[0] & NVFX_FP_OP_COND_WRITE_ENABLE)) return false;
        if (!in.conditional) return true;
        const uint32_t test = hw[1] >> NVFX_FP_OP_COND_SWZ_X_SHIFT;
        return (test & 0xFF) == (test & 3) * 0x55u;
    }

    void collectValues()
    {
        const int n = static_cast<int>(code_.size());
        const Bits none(static_cast<size_t>(n) / 64 + 1, 0);
        valueOfRoot_.assign(n, -1);
        for (int i = 0; i < n; ++i) {
            const Instr& in = code_[i];
            if (!in.writes) continue;
            const int root = find(i);
            if (valueOfRoot_[root] < 0) {
                valueOfRoot_[root] = static_cast<int>(values_.size());
                Value v;
                v.root = root; v.half = in.half; v.first = i; v.reg = in.reg;
                v.at.fill(none);
                values_.push_back(std::move(v));
            }
            Value& v = values_[valueOfRoot_[root]];
            v.lanes |= in.mask;
            v.laneFree &= laneFree(in);
            // Also a lane nobody reads is written over at the next points.
            for (int l = 0; l < 4; ++l)
                if (in.mask & (1 << l))
                    for (int s : in.succ) setBit(v.at[l], s);
        }
        for (int p = 0; p <= n; ++p)
            for (int c = 0; c < kCells; ++c) {
                if (!live_[p][c]) continue;
                for (int d : writesAt(p, c)) {
                    if (d < 0) continue;
                    Value& v = values_[valueOfRoot_[find(d)]];
                    setBit(v.at[c % 4], p);
                    if (p == n) v.pinned = true;
                }
            }
        for (Value& v : values_)
            for (const Bits& b : v.at)
                for (uint64_t w : b)
                    for (; w; w &= w - 1) ++v.size;
    }

    // The values in full registers that a half register holds just as well.
    // Whole numbers up to 2048 are exact in a half: the 0 or 1 of a comparison,
    // and what selects, products and sums make of such numbers.  Only the place
    // changes; each instruction keeps its precision, so a comparison does not
    // round what it compares.
    //
    // `bound` is the largest magnitude a value can have, or kOther when it can
    // be something else.  It starts at 0 and only grows; one that still grows
    // after a few rounds (a counter in a loop) is given up.
    std::vector<int> smallNumbers() const
    {
        constexpr double kExact = 2048.0, kOther = -1.0;
        constexpr int kRounds = 16;
        std::vector<double> bound(values_.size(), 0.0);
        std::vector<char> stays(values_.size(), 0);
        for (size_t v = 0; v < values_.size(); ++v) stays[v] = values_[v].half || values_[v].pinned;
        const auto valueAt = [&](int d) { return static_cast<size_t>(valueOfRoot_[rootOf(d)]); };
        for (const Instr& in : code_)
            if (in.info.lanes == Lanes::Fixed)      // a coordinate, or bits to unpack
                for (int d : in.value)
                    if (d >= 0) stays[valueAt(d)] = 1;
        std::vector<char> fromUniform(words_.size() + 1, 0);
        for (const auto& u : attrs_.embeddedUniforms)
            for (uint32_t at : u.ucodeByteOffsets)
                if (at / 4 < fromUniform.size()) fromUniform[at / 4] = 1;

        const auto sourceBound = [&](const Instr& in, int s) {
            const uint32_t src = words_[in.word + 1 + static_cast<size_t>(s)];
            const uint32_t type = (src & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT;
            if (type == NVFX_FP_REG_TYPE_TEMP)
                return in.value[static_cast<size_t>(s)] < 0 ? kOther : bound[valueAt(in.value[static_cast<size_t>(s)])];
            if (type != NVFX_FP_REG_TYPE_CONST || fromUniform[in.word + 4]) return kOther;
            const int lanes = in.info.reads[s] ? in.info.reads[s] : in.mask;
            double most = 0.0;
            for (int l = 0; l < 4; ++l) {
                if (!(lanes & (1 << l))) continue;
                float x = 0.0f;
                std::memcpy(&x, &words_[in.word + 4 + static_cast<size_t>(swizzleOf(src, l))], sizeof x);
                const double size = std::fabs(static_cast<double>(x));
                if (!(size <= kExact) || size != std::floor(size)) return kOther;
                most = std::max(most, size);
            }
            return most;
        };
        const auto resultBound = [&](const Instr& in) {
            if ((words_[in.word + 2] >> NVFX_FP_OP_DST_SCALE_SHIFT) & 7) return kOther;
            const auto atMost = [&](double value, std::initializer_list<double> from) {
                for (double f : from)
                    if (f < 0.0) return kOther;
                return value <= kExact ? value : kOther;
            };
            if (in.op >= 0x0A && in.op <= 0x0F) return 1.0;                     // the six comparisons
            if (in.info.arity < 1) return kOther;
            const double a = sourceBound(in, 0);
            const double b = in.info.arity > 1 ? sourceBound(in, 1) : 0.0;
            const double c = in.info.arity > 2 ? sourceBound(in, 2) : 0.0;
            switch (in.op) {
            case 0x01: return atMost(a, {a});                                   // MOV
            case 0x02: return atMost(a * b, {a, b});                            // MUL
            case 0x03: return atMost(a + b, {a, b});                            // ADD
            case 0x04: return atMost(a * b + c, {a, b, c});                     // MAD
            case 0x05: return atMost(3.0 * a * b, {a, b});                      // DP3
            case 0x06: return atMost(4.0 * a * b, {a, b});                      // DP4
            case 0x38: return atMost(2.0 * a * b, {a, b});                      // DP2
            case 0x08: case 0x09: return atMost(std::max(a, b), {a, b});        // MIN MAX
            default: return kOther;
            }
        };
        bool changed = true;
        for (int round = 0; changed; ++round) {
            changed = false;
            for (size_t i = 0; i < code_.size(); ++i) {
                if (!code_[i].writes) continue;
                double& known = bound[valueAt(static_cast<int>(i))];
                if (known < 0.0) continue;
                const double now = resultBound(code_[i]);
                if (now >= 0.0 && now <= known) continue;
                known = now < 0.0 || round >= kRounds ? kOther : now;
                changed = true;
            }
        }
        std::vector<int> out;
        for (size_t v = 0; v < values_.size(); ++v)
            if (!stays[v] && bound[v] >= 0.0) out.push_back(static_cast<int>(v));
        return out;
    }
    int rootOf(int a) const { while (parent_[static_cast<size_t>(a)] != a) a = parent_[static_cast<size_t>(a)]; return a; }

    // Every way to put the lanes of `lanes` into different lanes, the one that
    // moves nothing first, then in rising order.
    static std::vector<std::array<int, 4>> laneMaps(int lanes)
    {
        std::vector<std::array<int, 4>> maps{{{0, 1, 2, 3}}};
        for (int code = 0; code < 256; ++code) {
            std::array<int, 4> map{{0, 1, 2, 3}};
            int taken = 0;
            bool good = true, same = true;
            for (int l = 0; l < 4; ++l) {
                const int to = code >> (2 * (3 - l)) & 3;
                if (!(lanes & (1 << l))) { good &= to == 0; continue; }
                good &= !(taken & (1 << to));
                taken |= 1 << to;
                map[static_cast<size_t>(l)] = to;
                same &= to == l;
            }
            if (good && !same) maps.push_back(map);
        }
        return maps;
    }

    // The registers the values need at once, whatever their places are.
    int leastCount() const
    {
        int most = 0;
        for (size_t p = 0; p <= code_.size(); ++p) {
            int halves = 0;
            for (const Value& v : values_)
                for (const Bits& lane : v.at)
                    if (lane[p / 64] >> (p % 64) & 1) halves += v.half ? 1 : 2;
            most = std::max(most, halves);
        }
        return std::max(2, (most + 7) / 8);
    }

    // First fit once more with one register less, as long as registers cost
    // time: a value that finds no place goes before all others the next time.
    void placeAgain(std::vector<Place>& best, int& bestCount) const
    {
        const char* setting = std::getenv("RSX_FP_PLACE_AGAIN");   // for the tests: the number of rounds
        const int rounds = setting ? std::atoi(setting) : kPlaceRounds;
        if (rounds <= 0 || fpRegisterTime(bestCount) <= 1000) return;
        const int least = leastCount();
        std::vector<int> before(values_.size(), 0);
        for (int round = 1; round <= rounds && bestCount > least && fpRegisterTime(bestCount) > 1000; ++round) {
            std::vector<Place> places;
            int without = -1;
            const int count = place(3 + round % 3, places, &before, bestCount - 1, &without);
            if (count > 0) { bestCount = count; best = std::move(places); }
            else if (without >= 0) before[static_cast<size_t>(without)] = round;
            else return;
        }
    }

    // First fit in one of three orders, returns the register count, or 0 when an
    // index passes the limit.  In orders 0 to 2 only values of one lane change
    // their lane, in 3 to 5, the same orders, also those of two and three.
    // `before`: values with a higher number come first.  `limit`: the registers
    // there are; `without` gets the value that found no place in them.
    int place(int order, std::vector<Place>& places, const std::vector<int>* before = nullptr,
              int limit = kIndexLimit, int* without = nullptr) const
    {
        const bool wide = order >= 3;
        order %= 3;
        std::vector<int> turn(values_.size());
        std::iota(turn.begin(), turn.end(), 0);
        const auto width = [](const Value& v) { return (v.lanes & 1) + (v.lanes >> 1 & 1) + (v.lanes >> 2 & 1) + (v.lanes >> 3 & 1); };
        std::stable_sort(turn.begin(), turn.end(), [&](int a, int b) {
            const Value &x = values_[a], &y = values_[b];
            if (x.pinned != y.pinned) return x.pinned;
            if (before && (*before)[a] != (*before)[b]) return (*before)[a] > (*before)[b];
            if (order == 1 && (width(x) > 1) != (width(y) > 1)) return width(x) > 1;
            if (order == 2 && x.size != y.size) return x.size > y.size;
            if (x.first != y.first) return x.first < y.first;
            return a < b;
        });
        std::array<std::vector<std::array<int, 4>>, 16> maps;
        for (int lanes = 1; lanes < 16; ++lanes) maps[static_cast<size_t>(lanes)] = laneMaps(lanes);
        const Bits none(code_.size() / 64 + 1, 0);
        std::vector<Bits> busy(kCells, none);
        const auto free = [&](const Value& v, int lane, int reg, int to) {
            const Bits& at = v.at[static_cast<size_t>(lane)];
            if (meets(at, busy[cellOf(v.half, reg, to)])) return false;
            if (v.half) return !meets(at, busy[cellAround(reg, to)]);
            for (int c : cellsInside(reg, to))
                if (c >= 0 && meets(at, busy[c])) return false;
            return true;
        };
        places.assign(values_.size(), Place{});
        int count = 2;
        for (int at : turn) {
            const Value& v = values_[at];
            const bool moves = v.laneFree && !v.pinned && (width(v) == 1 || (wide && width(v) < 4));
            const auto& ways = maps[static_cast<size_t>(v.lanes)];
            bool done = false;
            for (int reg = v.pinned ? v.reg : 0; !done; ++reg) {
                if (v.pinned && reg != v.reg) return 0;
                if (reg >= kIndexLimit || (v.half ? reg / 2 : reg) >= limit) {
                    if (without && !v.pinned) *without = at;
                    return 0;
                }
                std::array<int, 4> fits{};   // the lanes of the register each lane can have
                for (int l = 0; l < 4; ++l)
                    if (v.lanes & (1 << l))
                        for (int to = 0; to < 4; ++to)
                            if ((moves || to == l) && free(v, l, reg, to)) fits[static_cast<size_t>(l)] |= 1 << to;
                // The lanes the value has today first, then the others.
                for (size_t way = 0; way < (moves ? ways.size() : 1) && !done; ++way) {
                    bool fit = true;
                    for (size_t l = 0; l < 4 && fit; ++l)
                        fit = !(v.lanes & (1 << l)) || (fits[l] & (1 << ways[way][l]));
                    if (!fit) continue;
                    for (int l = 0; l < 4; ++l) {
                        if (!(v.lanes & (1 << l))) continue;
                        merge(busy[cellOf(v.half, reg, ways[way][static_cast<size_t>(l)])], v.at[l]);
                    }
                    places[at] = {reg, ways[way], way == 0};
                    count = std::max(count, (v.half ? reg / 2 : reg) + 1);
                    done = true;
                }
            }
        }
        return count;
    }

    std::optional<FpReassigned> rewrite(const std::vector<Place>& places, int count)
    {
        for (const Instr& in : code_) {
            uint32_t* hw = &words_[in.word];
            for (int s = 0; s < in.info.arity; ++s) {
                if (in.value[s] < 0) continue;
                const int at = valueOfRoot_[find(in.value[s])];
                const Place& p = places[at];
                uint32_t& src = hw[s + 1];
                src = (src & ~((0x3Fu << NVFX_FP_REG_SRC_SHIFT) | NVFX_FP_REG_SRC_HALF)) |
                      (static_cast<uint32_t>(p.reg) << NVFX_FP_REG_SRC_SHIFT) |
                      (values_[at].half ? NVFX_FP_REG_SRC_HALF : 0u);
                if (p.same) continue;
                for (int l = 0; l < 4; ++l) {
                    const int had = swizzleOf(src, l);     // a lane it does not have: not needed
                    setSwizzle(src, l, p.lane[static_cast<size_t>((values_[at].lanes & (1 << had)) ? had : firstLane(values_[at]))]);
                }
            }
            if (!in.writes) continue;
            const int written = valueOfRoot_[find(static_cast<int>(&in - code_.data()))];
            const Place& p = places[written];
            hw[0] = (hw[0] & ~((0x3Fu << NVFX_FP_OP_OUT_REG_SHIFT) | NVFX_FP_OP_OUT_REG_HALF)) |
                    (static_cast<uint32_t>(p.reg) << NVFX_FP_OP_OUT_REG_SHIFT) |
                    (values_[written].half ? NVFX_FP_OP_OUT_REG_HALF : 0u);
            if (p.same) continue;
            int mask = 0;
            std::array<int, 4> from{};
            for (int l = 0; l < 4; ++l)
                if (in.mask & (1 << l)) {
                    mask |= 1 << p.lane[static_cast<size_t>(l)];
                    from[static_cast<size_t>(p.lane[static_cast<size_t>(l)])] = l;
                }
            moveLanes(hw, in, mask, from);
        }
        FpReassigned out;
        out.registerCount = count;
        out.words.reserve(words_.size());
        for (uint32_t w : words_) out.words.push_back(halfswap(w));
        return out;
    }
    // ---- Copies ---------------------------------------------------------
    //
    // Takes register copies out of the finished program.  A copy goes when
    // one of four changes makes it needless, none of which needs a new
    // register:
    //  - rename: the value it reads is written into the copy's own register
    //    from the start, when nothing else uses that register meanwhile;
    //  - sink: the one instruction that computes the value runs where the copy
    //    stands and writes its target, under its condition, when the operands
    //    are still the same there;
    //  - forward: the readers of the copy read the original, when it is still
    //    unchanged there;
    //  - exchange: as rename, and the values that use the register meanwhile
    //    move to others that the program has.
    // A value may go from a full register to a half one when the copy was all
    // that read it: the store rounds as the copy did.  It never goes the other
    // way, which would keep bits that the half register dropped.
public:
    int lanesMoved() const { return lanesMoved_; }
    bool wouldMove() const { return wouldMove_; }
    std::optional<FpWithoutCopies> removeCopies(bool keepUnreadFetches, int steps, bool move, bool ask = false)
    {
        keepUnreadFetches_ = keepUnreadFetches;
        move_ = move;
        ask_ = ask && !move;
        FpWithoutCopies out;
        for (size_t e = 0; e < attrs_.embeddedUniforms.size(); ++e)
            for (uint32_t at : attrs_.embeddedUniforms[e].ucodeByteOffsets) patched_[at] = static_cast<int>(e);
        // The tests choose some of the steps.
        if (const char* chosen = std::getenv("RSX_FP_COPIES")) steps = std::atoi(chosen);
        divide_ = (steps & 32) != 0;
        int idle = 0;
        for (int round = 0; round < 5 * kCopyRounds && idle < 5; ++round) {
            const int step = round % 5;
            ++idle;
            if (!(steps & (1 << step))) continue;
            if (!analyse() || hasIf_) break;
            const std::vector<uint32_t> before = words_;
            const int removed = step == 0 ? copyRound() : step == 1 ? joinRound()
                              : step == 2 ? constantRound()
                              : step == 3 ? foldRound() : blendRound();
            if (removed == 0 && !folded_) continue;
            if (!dropMarked()) { words_ = before; continue; }
            out.removed += removed;
            idle = 0;
        }
        if (std::getenv("RSX_FP_JOIN_MOVE_REPORT") != nullptr && (lanesMoved_ || noFreeLane_))
            std::fprintf(stderr, "join-move: first round %d moved to a free lane, %d found none; all rounds %d moved\n",
                         lanesMovedFirst_, noFreeLane_, lanesMoved_);
        if (out.removed == 0 || !analyse()) return std::nullopt;
        int count = 2;
        for (const Instr& in : code_) {
            if (in.writes) count = std::max(count, (in.half ? in.reg / 2 : in.reg) + 1);
            for (const auto& need : in.reads)
                for (int c : need) count = std::max(count, (cellHalf(c) ? cellReg(c) / 2 : cellReg(c)) + 1);
        }
        out.registerCount = std::min<int>(count, attrs_.registerCount);
        out.words.reserve(words_.size());
        for (uint32_t w : words_) out.words.push_back(halfswap(w));
        out.constantAt = constantAt_;
        return out;
    }

    // ---- Loads of 0 into a part that nothing wrote ------------------------
    // A register part that a program never wrote reads as 0 on the hardware,
    // also directly after another program left other values in every register
    // (measured for R1..R46 and H2..H47 with 2 to 47 declared registers).  So
    // The same holds for a part that the program itself writes after the read,
    // in each pixel and in a second draw.  So `MOV R1.w, 0` goes when nothing
    // wrote that part before it.  Kept as they are: programs with a branch or a
    // loop, a part that an instruction writes under a condition, a part that an
    // output is made of, R0 with H0 and H1, -0, and a 0 that goes into a texture
    // read with a given level.  The register count stays, so every part that
    // is read lies inside the declared count.
    std::optional<FpWithoutCopies> removeZeroLoads()
    {
        for (size_t e = 0; e < attrs_.embeddedUniforms.size(); ++e)
            for (uint32_t at : attrs_.embeddedUniforms[e].ucodeByteOffsets) patched_[at] = static_cast<int>(e);
        if (!analyse()) return std::nullopt;
        const int n = static_cast<int>(code_.size());
        for (const Instr& in : code_)
            if (branch(in)) return std::nullopt;
        // Under a condition: who writes each cell, and each register in any lane.
        std::vector<char> byCondition(kCells, 0), anyByCondition(2 * kRegs, 0);
        for (const Instr& in : code_) {
            if (!in.writes || !in.conditional) continue;
            anyByCondition[static_cast<size_t>((in.half ? kRegs : 0) + in.reg)] = 1;
            for (int l = 0; l < 4; ++l)
                if (in.mask & (1 << l)) byCondition[static_cast<size_t>(cellOf(in.half, in.reg, l))] = 1;
        }
        // Written so far, the same two ways.
        std::vector<char> written(kCells, 0), anyWritten(2 * kRegs, 0);
        // A 0 stays where it goes into a texture read that is given its level
        // (TXD, TXL, TXB), directly or through one instruction.  Measured on the
        // PS3: two programs with such a read took 1.4 and 1.7 percent longer
        // without the load when the texture was 2048 wide with mipmaps, and 2.4
        // to 2.8 percent less with three other kinds of texture.  Why is not
        // known.  For the tests: RSX_FP_ZERO_LOADS_LEVEL=0 leaves this rule out.
        const char* level = std::getenv("RSX_FP_ZERO_LOADS_LEVEL");
        const bool keepForLevel = !(level && level[0] == '0');
        const auto givenLevel = [](unsigned op) { return op == 0x19 || op == 0x2F || op == 0x31; };
        const auto readsResultOf = [&](int k, int maker) {
            for (int src = 0; src < 3; ++src)
                for (int c : code_[k].reads[src]) {
                    const auto& w = writesAt(k, c);
                    if (std::find(w.begin(), w.end(), maker) != w.end()) return true;
                }
            return false;
        };
        const auto feedsLevelRead = [&](int load) {
            for (int k = load + 1; k < n; ++k) {
                if (!readsResultOf(k, load)) continue;
                if (givenLevel(code_[k].op)) return true;
                if (!code_[k].writes) continue;
                for (int j = k + 1; j < n; ++j)
                    if (givenLevel(code_[j].op) && readsResultOf(j, k)) return true;
            }
            return false;
        };
        startRound();
        FpWithoutCopies out;
        for (int d = 0; d < n; ++d) {
            const Instr& in = code_[d];
            const auto note = [&] {
                if (!in.writes) return;
                anyWritten[static_cast<size_t>((in.half ? kRegs : 0) + in.reg)] = 1;
                for (int l = 0; l < 4; ++l)
                    if (in.mask & (1 << l)) written[static_cast<size_t>(cellOf(in.half, in.reg, l))] = 1;
            };
            const auto zeroLoad = [&] {
                if (in.op != 0x01 || !in.writes || in.conditional || !hasBlock(in) || uniformOf(in) >= 0) return false;
                const uint32_t* hw = &words_[in.word];
                if (!isConstant(hw[1])) return false;
                if ((hw[0] & (NVFX_FP_OP_OUT_SAT | NVFX_FP_OP_COND_WRITE_ENABLE)) || ((hw[2] >> NVFX_FP_OP_DST_SCALE_SHIFT) & 7))
                    return false;
                if (hw[1] & NVFX_FP_REG_NEGATE) return false;
                // Measured are R1..R46 and H2..H47; R0 holds the colour.
                if (in.half ? in.reg < 2 || in.reg >= 48 : in.reg < 1 || in.reg > 46) return false;
                // The other view of the same bits: H2r and H2r+1 lie in Rr.
                const auto clear = [&](int reg) {
                    return reg >= 2 * kRegs || (!anyWritten[static_cast<size_t>(reg)] && !anyByCondition[static_cast<size_t>(reg)]);
                };
                if (in.half ? !clear(in.reg / 2) : !clear(kRegs + 2 * in.reg) || !clear(kRegs + 2 * in.reg + 1)) return false;
                for (int l = 0; l < 4; ++l) {
                    if (!(in.mask & (1 << l))) continue;
                    const auto c = static_cast<size_t>(cellOf(in.half, in.reg, l));
                    if (words_[in.word + 4 + static_cast<size_t>(swizzleOf(hw[1], l))] != 0 || written[c] || byCondition[c])
                        return false;
                    // An output keeps its value.
                    const auto& last = writesAt(n, static_cast<int>(c));
                    if (live_[n][c] && std::find(last.begin(), last.end(), d) != last.end()) return false;
                }
                return true;
            };
            if (zeroLoad() && !(keepForLevel && feedsLevelRead(d))) {
                gone_[d] = 1;
                ++out.removed;
            } else {
                note();
            }
        }
        if (out.removed == 0 || !dropMarked()) return std::nullopt;
        out.registerCount = attrs_.registerCount;
        out.words.reserve(words_.size());
        for (uint32_t w : words_) out.words.push_back(halfswap(w));
        out.constantAt = constantAt_;
        return out;
    }

private:
    static constexpr int kCopyRounds = 16;
    std::vector<std::pair<uint32_t, uint32_t>> constantAt_;   // byte offset of a constant: before, now
    std::vector<char> gone_;                                  // instructions this round removes
    std::vector<int> moveTo_;                                 // a sunk instruction's new place, or -1
    std::vector<std::vector<uint32_t>> replaced_;             // an instruction's new words, when it gets a constant
    bool divide_ = true;
    bool folded_ = false;                                     // this round changed words without removing any
    std::map<uint32_t, int> patched_;                         // byte offset of a constant: the uniform it is

    void startRound()
    {
        gone_.assign(code_.size(), 0);
        moveTo_.assign(code_.size(), -1);
        replaced_.assign(code_.size(), {});
        folded_ = false;
    }
    // straightFrom[k]: the first instruction of the piece around k that runs
    // from top to bottom with no jump into it or out of it.
    std::vector<int> straightPieces() const
    {
        const int n = static_cast<int>(code_.size());
        std::vector<char> straight(n + 1, 1);
        for (int i = 0; i < n; ++i) {
            // A jump ends the piece where it lands and behind itself: the
            // last instruction of a loop goes back to its top, so the
            // instruction behind the loop runs once and that one in every pass.
            for (int s : code_[i].succ)
                if (s != i + 1) straight[s] = straight[i + 1] = 0;
            if (words_[code_[i].word + 2] >> 31) straight[i + 1] = straight[i] = 0;
        }
        std::vector<int> from(n + 1, 0);
        for (int k = 1; k <= n; ++k) from[k] = straight[k] ? from[k - 1] : k;
        return from;
    }
    // Cell c holds at `later` the value it holds at `earlier`, both in one
    // straight piece: the same writes reach both places, and no instruction
    // from `earlier` up to the one before `later` writes it, under a test or
    // not, in either view of its bits.  The writes that reach a place are not
    // enough inside a loop: a write under a test between the two reaches the
    // earlier place as well, through the next pass, and still the earlier one
    // sees the value of the pass before.
    // The steps that ask today reach neither the first half alone nor the
    // other view: inside one straight piece the same writes reach both places
    // when nothing writes between, and a program that reads through the
    // overlap of H and R is left alone as a whole.  No test can fail on
    // them; they stay for the steps that come.
    bool sameValue(int earlier, int later, int c) const
    {
        if (reach_[static_cast<size_t>(earlier)][static_cast<size_t>(c)] != reach_[static_cast<size_t>(later)][static_cast<size_t>(c)])
            return false;
        const std::vector<int> cells = sameStorage(c);
        for (int k = earlier; k < later; ++k) {
            const Instr& K = code_[static_cast<size_t>(k)];
            if (!K.writes) continue;
            for (int l = 0; l < 4; ++l)
                if ((K.mask & (1 << l)) && std::find(cells.begin(), cells.end(), cellOf(K.half, K.reg, l)) != cells.end())
                    return false;
        }
        return true;
    }
    static bool isConstant(uint32_t src)
    {
        return (src & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT == NVFX_FP_REG_TYPE_CONST;
    }
    bool branch(const Instr& in) const { return (words_[in.word + 2] >> 31) != 0; }
    bool hasBlock(const Instr& in) const
    {
        bool any = false;
        for (int s = 1; s <= 3; ++s) any |= isConstant(words_[in.word + s]);
        return any && !branch(in);
    }
    static uint32_t blockOffset(const Instr& in) { return static_cast<uint32_t>(in.word + 4) * 4; }
    int uniformOf(const Instr& in) const   // -1: values that stay as they are
    {
        const auto at = patched_.find(blockOffset(in));
        return at == patched_.end() ? -1 : at->second;
    }

    // The values an instruction reads from its constant block.
    struct Block
    {
        std::array<uint32_t, 4> value{{0, 0, 0, 0}};
        int used = 0;
        // The lane that holds `v`, taking a free one when there is none; -1: full.
        int lane(uint32_t v)
        {
            for (int l = 0; l < 4; ++l)
                if ((used & (1 << l)) && value[static_cast<size_t>(l)] == v) return l;
            for (int l = 0; l < 4; ++l)
                if (!(used & (1 << l))) { used |= 1 << l; value[static_cast<size_t>(l)] = v; return l; }
            return -1;
        }
    };
    int lanesRead(const Instr& in, int s, int mask) const { return in.info.reads[s] ? in.info.reads[s] : mask; }
    Block blockOf(const Instr& in, int mask) const
    {
        Block b;
        if (!hasBlock(in)) return b;
        for (int l = 0; l < 4; ++l) b.value[static_cast<size_t>(l)] = words_[in.word + 4 + static_cast<size_t>(l)];
        for (int s = 0; s < in.info.arity; ++s)
            if (isConstant(words_[in.word + 1 + static_cast<size_t>(s)]))
                for (int l = 0; l < 4; ++l)
                    if (lanesRead(in, s, mask) & (1 << l)) b.used |= 1 << swizzleOf(words_[in.word + 1 + static_cast<size_t>(s)], l);
        return b;
    }

    // ---- Equal operations ------------------------------------------------
    // `ADD R0.x, R0.x, c; ADD R0.y, R0.y, c` is one ADD with the mask xy.  The
    // later one joins the earlier one when its operands are the same there and
    // the lanes it writes are free from there on.  `MUL R1.x, a, R2; MUL R1.y,
    // R2, a` joins too: the two factors of MUL and MAD and the operands of ADD,
    // SEQ and SNE give the same result either way round, so the later one is
    // read with them exchanged when it fits the earlier one only so.  Never MIN
    // and MAX, whose result with a NaN on one side depends on the order.  The
    // order of the operands is no part of any test below: they ask which
    // registers are read and written, not in which operand.
    // For the tests: RSX_FP_JOIN_SWAP=0 leaves the exchange out.
    //
    // `MOV R2.x, b.x; MUL R2.y, a.x, R2.x; MOV R2.x, b.y; MUL R2.z, a.y, R2.x`:
    // the two copies write the SAME lane one after the other, because the lane
    // was given back in between.  The later one then takes another lane of
    // that register and joins the earlier one (`MOV R2.xw, b.xyyy`), and its
    // readers read that lane; in a later round the two MULs are an ordinary
    // pair.  The lane must be free from the earlier instruction to the last
    // reader of the later one's value (laneFreeFor), and that value must be
    // known to the end (valueLife): all its readers in the same straight piece,
    // each seeing this write alone, and no output.  No register is added: the
    // lane is one of a register the program has.  A register that holds an
    // output is left alone.  The lane it takes is then missing for the joins of
    // later rounds, and other counts can turn a choice between whole builds,
    // so a program can end longer with the moves: the caller builds the
    // finished program with and without them (lowerFragmentProgramGeneral).
    // For the tests: RSX_FP_JOIN_MOVE_REPORT prints how often it was done and
    // how often no lane was free.
    //
    // The instructions that read what `b` wrote into cell `x`, and the last of
    // them.  False when that value is an output, is needed outside the straight
    // piece that begins at or before `a` (through a branch or a loop), is read
    // together with another write, or has no reader.  A reader in front of `b`
    // that a loop leads back to always has a second write, since its first
    // pass does not come from `b`.
    bool valueLife(int a, int b, int x, const std::vector<int>& from, int& last, std::vector<int>& readers) const
    {
        const int n = static_cast<int>(code_.size());
        last = b;
        for (int p = 0; p <= n; ++p) {
            if (!live_[static_cast<size_t>(p)][static_cast<size_t>(x)]) continue;
            const auto& w = writesAt(p, x);
            if (!std::binary_search(w.begin(), w.end(), b)) continue;
            if (p == n || from[static_cast<size_t>(p)] > a || w.size() != 1) return false;
            last = std::max(last, p);
        }
        readers.clear();
        // A reader behind another write to the cell reads that one.
        for (int k = b + 1; k <= last; ++k) {
            const auto& w = writesAt(k, x);
            if (!std::binary_search(w.begin(), w.end(), b)) continue;
            for (const auto& need : code_[static_cast<size_t>(k)].reads)
                if (std::binary_search(need.begin(), need.end(), x)) { readers.push_back(k); break; }
        }
        return !readers.empty();
    }
    // The cell and the other view of the same bits: H2r and H2r+1 lie in Rr.
    static std::vector<int> sameStorage(int c)
    {
        std::vector<int> r{c};
        if (cellHalf(c)) r.push_back(cellAround(cellReg(c), c % 4));
        else for (int inside : cellsInside(cellReg(c), c % 4))
            if (inside >= 0) r.push_back(inside);
        return r;
    }
    // Cell `y` and what shares its bits hold nothing that is needed after `a`,
    // and nothing writes them from there to `last`.
    bool laneFreeFor(int a, int last, int y) const
    {
        const std::vector<int> cells = sameStorage(y);
        for (int c : cells)
            for (int p = a + 1; p <= last; ++p)
                if (live_[static_cast<size_t>(p)][static_cast<size_t>(c)]) return false;
        for (int k = a + 1; k < last; ++k) {
            const Instr& K = code_[static_cast<size_t>(k)];
            if (!K.writes) continue;
            for (int l = 0; l < 4; ++l)
                if ((K.mask & (1 << l)) && std::find(cells.begin(), cells.end(), cellOf(K.half, K.reg, l)) != cells.end())
                    return false;
        }
        return true;
    }
    bool holdsOutput(bool half, int reg) const
    {
        const int full = half ? reg / 2 : reg;
        for (const FpOutputRegister& o : attrs_.outputRegisters)
            if ((o.half ? o.reg / 2 : o.reg) == full) return true;
        return false;
    }
    // For the report.  A write that finds no lane is met again in every round,
    // so it is counted in the first one only, beside those moved in that round.
    int lanesMoved_ = 0, lanesMovedFirst_ = 0, noFreeLane_ = 0;
    bool move_ = true;
    // Without the moves: is there a write that would move?  Asked until the
    // first one; nothing is changed for it.
    bool ask_ = false, wouldMove_ = false;
    bool firstJoinRound_ = true;
    static bool eitherWayRound(uint32_t op)
    {
        return op == 0x02 || op == 0x03 || op == 0x04 || op == 0x0E || op == 0x0F;   // MUL ADD MAD SNE SEQ
    }
    // The first two source words with the operands exchanged.  What belongs to
    // the operand goes with it (register, lanes, sign, and the absolute value,
    // which has another bit in each word); the test in the first word and the
    // scale in the second stay.
    static void exchangeOperands(std::array<uint32_t, 3>& w)
    {
        constexpr uint32_t operand = (1u << 18) - 1;      // type, register, half, lanes, sign
        const uint32_t first = (w[1] & operand) | ((w[1] & NVFX_FP_OP_SRC1_ABS) ? static_cast<uint32_t>(NVFX_FP_OP_SRC0_ABS) : 0u);
        const uint32_t second = (w[0] & operand) | ((w[0] & NVFX_FP_OP_SRC0_ABS) ? static_cast<uint32_t>(NVFX_FP_OP_SRC1_ABS) : 0u);
        w[0] = (w[0] & ~(operand | static_cast<uint32_t>(NVFX_FP_OP_SRC0_ABS))) | first;
        w[1] = (w[1] & ~(operand | static_cast<uint32_t>(NVFX_FP_OP_SRC1_ABS))) | second;
    }
    int joinRound()
    {
        const int n = static_cast<int>(code_.size());
        startRound();
        const std::vector<int> from = straightPieces();
        const Bits none(static_cast<size_t>(n) / 64 + 1, 0);
        std::vector<Bits> claimed(kCells, none);
        std::vector<char> changed(n, 0);
        constexpr uint32_t maskBits = 0xFu << NVFX_FP_OP_OUTMASK_SHIFT, swizzles = 0xFFu << NVFX_FP_REG_SWZ_X_SHIFT;
        constexpr uint32_t testSwizzles = 0xFFu << NVFX_FP_OP_COND_SWZ_X_SHIFT;
        const auto shared = [](int c) { return sameStorage(c); };
        const char* swapSetting = std::getenv("RSX_FP_JOIN_SWAP");
        const bool swap = !(swapSetting && swapSetting[0] == '0');
        const bool move = move_;
        int removed = 0;
        for (int a = 0; a < n; ++a) {
            const Instr& A = code_[a];
            if (changed[a] || !A.writes || branch(A) || A.info.lanes != Lanes::Componentwise) continue;
            uint32_t* aw = &words_[A.word];
            if (aw[0] & NVFX_FP_OP_COND_WRITE_ENABLE) continue;
            const int uniform = hasBlock(A) ? uniformOf(A) : -1;
            int mask = A.mask;
            // What may differ in a source besides its lanes: the sign of a
            // fixed value, which can go into the block.
            std::array<uint32_t, 3> free{{swizzles, swizzles, swizzles}};
            if (hasBlock(A) && uniform < 0)
                for (int s = 0; s < A.info.arity; ++s)
                    if (isConstant(aw[s + 1])) free[static_cast<size_t>(s)] |= NVFX_FP_REG_NEGATE | kAbsBit[static_cast<size_t>(s)];
            for (int b = a + 1; b < n && b <= a + kJoinReach && from[b] <= a && mask != 0xF; ++b) {
                const Instr& B = code_[b];
                // Between the two no test changes.
                if (A.conditional && (words_[code_[b - 1].word] & NVFX_FP_OP_COND_WRITE_ENABLE)) break;
                if (B.op == 0x3D || B.op == 0x3E) break;
                if (changed[b] || !B.writes || B.op != A.op || B.reg != A.reg || B.half != A.half) continue;
                // A write to a lane that the earlier one writes: only one lane,
                // which may move to a free one.
                const bool sameLane = (B.mask & mask) != 0;
                if (sameLane && (!(move || (ask_ && !wouldMove_)) || (B.mask & (B.mask - 1)) || A.conditional || B.conditional ||
                                 holdsOutput(B.half, B.reg)))
                    continue;
                const uint32_t* bw = &words_[B.word];
                if ((aw[0] ^ bw[0]) & ~(maskBits | NVFX_FP_OP_PROGRAM_END)) continue;
                // The sources of the later one, as they are or exchanged.
                std::array<uint32_t, 3> bs{{bw[1], bw[2], bw[3]}};
                const auto alike = [&] {
                    return !((aw[1] ^ bs[0]) & ~(free[0] | testSwizzles)) &&
                           !(((aw[2] ^ bs[1]) & ~free[1]) | ((aw[3] ^ bs[2]) & ~free[2]));
                };
                if (!alike()) {
                    if (!swap || !eitherWayRound(static_cast<uint32_t>(A.op))) continue;
                    exchangeOperands(bs);
                    if (!alike()) continue;
                }
                if (hasBlock(A) && uniformOf(B) != uniform) continue;
                bool ok = true;
                for (int s = 0; s < B.info.arity && ok; ++s)
                    for (int c : B.reads[s]) ok = ok && sameValue(a, b, c);
                Bits between = none;
                for (int p = a + 1; p <= b; ++p) setBit(between, p);
                // The lane the later one writes, and the lane it is to write.
                int was = -1, to = -1, last = b;
                std::vector<int> readers;
                if (sameLane && ok) {
                    while (!(B.mask & (1 << ++was))) {}
                    ok = valueLife(a, b, cellOf(B.half, B.reg, was), from, last, readers);
                    for (int k : readers) ok = ok && !changed[k];
                    if (ok) {
                        for (int p = b + 1; p <= last; ++p) setBit(between, p);
                        for (int l = 0; l < 4 && to < 0; ++l) {
                            if (mask & (1 << l)) continue;
                            const int y = cellOf(B.half, B.reg, l);
                            bool open = laneFreeFor(a, last, y);
                            for (int c : sameStorage(y)) open = open && !meets(claimed[c], between);
                            if (open) to = l;
                        }
                        if (to < 0) { noFreeLane_ += firstJoinRound_ && move; ok = false; }
                    }
                }
                for (int l = 0; l < 4 && ok && !sameLane; ++l) {
                    if (!(B.mask & (1 << l))) continue;
                    const int cell = cellOf(B.half, B.reg, l);
                    for (int c : shared(cell)) {
                        ok = ok && !meets(claimed[c], between);
                        // The old value of the lane may still be there for this
                        // one itself, which then reads it earlier.
                        if (c == cell) {
                            for (int k = a + 1; k < b && ok; ++k)
                                for (const auto& need : code_[k].reads)
                                    ok = ok && !std::binary_search(need.begin(), need.end(), c);
                        } else {
                            for (int p = a + 1; p <= b && ok; ++p) ok = !live_[p][c];
                        }
                    }
                }
                for (int k = a + 1; k < b && ok && !sameLane; ++k) {
                    const Instr& K = code_[k];
                    if (!K.writes) continue;
                    if (K.half == B.half) ok = K.reg != B.reg || !(K.mask & B.mask);
                    else ok = K.half ? K.reg / 2 != B.reg : B.reg / 2 != K.reg;
                }
                if (!ok) continue;
                // The lanes the earlier one gets.
                const int added = sameLane ? 1 << to : B.mask;
                // The constants of both in one block.
                std::array<uint32_t, 3> src{{aw[1], aw[2], aw[3]}};
                Block both;
                for (int s = 0; s < B.info.arity && ok; ++s) {
                    const uint32_t signs = NVFX_FP_REG_NEGATE | kAbsBit[static_cast<size_t>(s)];
                    const bool fixed = isConstant(bs[static_cast<size_t>(s)]) && uniform < 0;
                    int first = -1;
                    for (int l = 0; l < 4 && ok; ++l) {
                        if (!((mask | added) & (1 << l))) continue;
                        const Instr& I = (added & (1 << l)) ? B : A;
                        const uint32_t from_ = &I == &B ? bs[static_cast<size_t>(s)] : words_[I.word + 1 + static_cast<size_t>(s)];
                        int lane = swizzleOf(from_, &I == &B && sameLane ? was : l);
                        if (fixed) {
                            uint32_t v = words_[I.word + 4 + static_cast<size_t>(lane)];
                            if (from_ & kAbsBit[static_cast<size_t>(s)]) v &= 0x7FFFFFFFu;
                            if (from_ & NVFX_FP_REG_NEGATE) v ^= 0x80000000u;
                            lane = both.lane(v);
                        }
                        if (lane < 0) ok = false;
                        else setSwizzle(src[static_cast<size_t>(s)], l, lane);
                        if (first < 0) first = lane;
                    }
                    if (!fixed || !ok) continue;
                    src[static_cast<size_t>(s)] &= ~signs;
                    for (int l = 0; l < 4; ++l)
                        if (!((mask | added) & (1 << l))) setSwizzle(src[static_cast<size_t>(s)], l, first);
                }
                if (!ok) continue;
                // Every test is passed: with the moves this write moves.
                if (sameLane && !move) { wouldMove_ = true; continue; }
                for (int s = 0; s < 3; ++s) aw[s + 1] = src[static_cast<size_t>(s)];
                if (A.conditional)
                    for (int l = 0; l < 4; ++l)
                        if (B.mask & (1 << l)) {
                            const int shift = NVFX_FP_OP_COND_SWZ_X_SHIFT + 2 * l;
                            aw[1] = (aw[1] & ~(3u << shift)) | (bw[1] & (3u << shift));
                        }
                if (hasBlock(A) && uniform < 0)
                    for (int l = 0; l < 4; ++l) words_[A.word + 4 + static_cast<size_t>(l)] = both.value[static_cast<size_t>(l)];
                mask |= added;
                aw[0] = (aw[0] & ~maskBits) | (static_cast<uint32_t>(mask) << NVFX_FP_OP_OUTMASK_SHIFT);
                for (int l = 0; l < 4; ++l)
                    if (added & (1 << l))
                        for (int c : shared(cellOf(B.half, B.reg, l))) merge(claimed[c], between);
                // The readers of the moved value read its new lane.  Each of
                // them sees this write alone in that lane (valueLife), so every
                // lane `was` of the register in its sources is this value.
                for (int k : readers) {
                    for (int q = 0; q < 3; ++q) {
                        const auto& need = code_[k].reads[static_cast<size_t>(q)];
                        if (!std::binary_search(need.begin(), need.end(), cellOf(B.half, B.reg, was))) continue;
                        uint32_t& word = words_[code_[k].word + 1 + static_cast<size_t>(q)];
                        for (int l = 0; l < 4; ++l)
                            if (swizzleOf(word, l) == was) setSwizzle(word, l, to);
                    }
                    changed[k] = 1;
                }
                if (sameLane) { ++lanesMoved_; lanesMovedFirst_ += firstJoinRound_; }
                gone_[b] = changed[a] = changed[b] = 1;
                ++removed;
            }
        }
        firstJoinRound_ = false;
        return removed;
    }
    static constexpr int kJoinReach = 256;
    static constexpr std::array<uint32_t, 3> kAbsBit{{NVFX_FP_OP_SRC0_ABS, NVFX_FP_OP_SRC1_ABS, NVFX_FP_OP_SRC1_ABS}};

    // ---- Fixed values ----------------------------------------------------
    // `MOV R1, c; DP4 R0.x, R2, R1` is `DP4 R0.x, R2, c`.  An instruction has
    // one block of four values.  A load goes only when all its readers can take
    // the values, and a group of loads only when the program does not grow: a
    // block is as long as an instruction.
    static bool exactInHalf(uint32_t v)
    {
        const uint32_t exponent = (v >> 23) & 0xFF;
        if ((v & 0x7FFFFFFFu) == 0) return true;
        return exponent >= 113 && exponent <= 142 && (v & 0x1FFFu) == 0;
    }
    int constantRound()
    {
        const int n = static_cast<int>(code_.size());
        startRound();
        // The loads, and the value each puts in a lane.
        std::vector<char> load(n, 0);
        std::vector<std::array<uint32_t, 4>> value(n);
        for (int d = 0; d < n; ++d) {
            const Instr& in = code_[d];
            if (in.op != 0x01 || branch(in) || !in.writes || in.conditional || !hasBlock(in)) continue;
            const uint32_t* hw = &words_[in.word];
            if ((hw[0] & (NVFX_FP_OP_OUT_SAT | NVFX_FP_OP_COND_WRITE_ENABLE)) || ((hw[2] >> NVFX_FP_OP_DST_SCALE_SHIFT) & 7)) continue;
            const unsigned precision = (hw[0] & NVFX_FP_OP_PRECISION_MASK) >> NVFX_FP_OP_PRECISION_SHIFT;
            bool ok = uniformOf(in) < 0 && precision <= NVFX_FP_PRECISION_FP16;
            for (int l = 0; l < 4; ++l) {
                if (!(in.mask & (1 << l))) continue;
                uint32_t v = words_[in.word + 4 + static_cast<size_t>(swizzleOf(hw[1], l))];
                constexpr uint32_t sign = 0x80000000u;
                if (hw[1] & NVFX_FP_OP_SRC0_ABS) v &= ~sign;
                if (hw[1] & NVFX_FP_REG_NEGATE) v ^= sign;
                value[d][static_cast<size_t>(l)] = v;
                if (in.half || precision == NVFX_FP_PRECISION_FP16) ok = ok && exactInHalf(v);
            }
            load[d] = ok;
        }
        for (int c = 0; c < kCells; ++c)
            if (live_[n][c])
                for (int d : writesAt(n, c))
                    if (d >= 0) load[d] = 0;
        const auto defsOf = [&](int k, int s) {
            std::vector<int> r;
            for (int c : code_[k].reads[s])
                for (int d : writesAt(k, c))
                    if (std::find(r.begin(), r.end(), d) == r.end()) r.push_back(d);
            return r;
        };
        // Takes the loads of every source of k that only loads feed; false when
        // the values do not fit.
        const auto take = [&](int k, bool write) {
            const Instr& in = code_[k];
            Block block = blockOf(in, in.mask);
            std::vector<uint32_t> words(words_.begin() + static_cast<std::ptrdiff_t>(in.word),
                                        words_.begin() + static_cast<std::ptrdiff_t>(in.word + 4));
            for (int s = 0; s < in.info.arity; ++s) {
                const auto defs = defsOf(k, s);
                if (defs.empty() || !std::all_of(defs.begin(), defs.end(), [&](int d) { return load[d] != 0; })) continue;
                if (in.info.lanes == Lanes::Fixed || (hasBlock(in) && uniformOf(in) >= 0)) return false;
                uint32_t& src = words[static_cast<size_t>(s) + 1];
                const uint32_t old = src;
                const int reg = static_cast<int>((old >> NVFX_FP_REG_SRC_SHIFT) & 0x3F);
                const bool half = (old & NVFX_FP_REG_SRC_HALF) != 0;
                int first = -1;
                for (int l = 0; l < 4; ++l) {
                    if (!(lanesRead(in, s, in.mask) & (1 << l))) continue;
                    const auto& from = writesAt(k, cellOf(half, reg, swizzleOf(old, l)));
                    if (from.size() != 1) return false;
                    const int lane = block.lane(value[from.front()][static_cast<size_t>(swizzleOf(old, l))]);
                    if (lane < 0) return false;
                    if (first < 0) first = lane;
                    setSwizzle(src, l, lane);
                }
                for (int l = 0; l < 4; ++l)
                    if (!(lanesRead(in, s, in.mask) & (1 << l))) setSwizzle(src, l, first);
                src = (src & ~(NVFX_FP_REG_TYPE_MASK | (0x3Fu << NVFX_FP_REG_SRC_SHIFT) | static_cast<uint32_t>(NVFX_FP_REG_SRC_HALF))) |
                      (NVFX_FP_REG_TYPE_CONST << NVFX_FP_REG_TYPE_SHIFT);
            }
            if (write) {
                words.insert(words.end(), block.value.begin(), block.value.end());
                replaced_[k] = std::move(words);
            }
            return true;
        };
        // Loads with a reader that cannot take them stay, and then those that
        // share a reader with them.
        std::vector<char> reads(n, 0);
        for (bool again = true; again;) {
            again = false;
            for (int k = 0; k < n; ++k) {
                bool some = false, all = true;
                for (int s = 0; s < code_[k].info.arity; ++s) {
                    const auto defs = defsOf(k, s);
                    const bool any = std::any_of(defs.begin(), defs.end(), [&](int d) { return d >= 0 && load[d]; });
                    some |= any;
                    if (any) all = all && std::all_of(defs.begin(), defs.end(), [&](int d) { return d >= 0 && load[d]; });
                }
                reads[k] = some;
                if (!some || (all && take(k, false))) continue;
                for (int s = 0; s < code_[k].info.arity; ++s)
                    for (int d : defsOf(k, s))
                        if (d >= 0 && load[d]) { load[d] = 0; again = true; }
            }
        }
        // Groups that share readers: the program must not grow.
        std::vector<int> group(n);
        std::iota(group.begin(), group.end(), 0);
        const auto root = [&](int a) { while (group[a] != a) a = group[a]; return a; };
        for (int k = 0; k < n; ++k) {
            if (!reads[k]) continue;
            for (int s = 0; s < code_[k].info.arity; ++s)
                for (int d : defsOf(k, s))
                    if (d >= 0 && load[d]) {
                        const int x = root(d), y = root(k);
                        if (x != y) group[std::max(x, y)] = std::min(x, y);
                    }
        }
        std::vector<int> grows(n, 0);
        for (int d = 0; d < n; ++d) {
            if (load[d]) grows[root(d)] -= 2;
            if (reads[d] && !load[d] && !hasBlock(code_[d])) grows[root(d)] += 1;
        }
        int removed = 0;
        for (int d = 0; d < n; ++d) {
            if (load[d] && grows[root(d)] > 0) continue;
            if (load[d]) { gone_[d] = 1; ++removed; }
        }
        for (int k = 0; k < n; ++k)
            if (reads[k] && grows[root(k)] <= 0 && !gone_[k]) {
                bool some = false;
                for (int s = 0; s < code_[k].info.arity; ++s)
                    for (int d : defsOf(k, s)) some |= d >= 0 && load[d];
                if (some) take(k, true);
            }
        return removed;
    }

    bool analyse()
    {
        code_.clear(); values_.clear(); valueOfRoot_.clear(); reach_.clear(); live_.clear();
        // Without a known output every instruction would look unread.
        if (attrs_.outputRegisters.empty()) return false;
        if (!decode() || !followWrites() || !followReads()) return false;
        collectValues();
        return true;
    }

    // ---- What one instruction can do for the next ------------------------
    // The only reader of a result can leave its work to the instruction that
    // makes the result:
    //  - `MOV_SAT R1, R0`: the instruction itself limits to 0..1;
    //  - `MUL R1, R0, 0.5` (2 4 8, 0.5 0.25 0.125): it scales its result;
    //  - `RCP R0, R2; MUL R1, R3, R0` is `DIV R1, R3, R2`, also for several
    //    MUL that read the one reciprocal.
    // The first two leave a copy, which the next round of copies takes out.
    static int scaleCode(uint32_t value)     // 0: none
    {
        switch (value) {
        case 0x40000000u: return 1;          // 2
        case 0x40800000u: return 2;          // 4
        case 0x41000000u: return 3;          // 8
        case 0x3F000000u: return 5;          // 1/2
        case 0x3E800000u: return 6;          // 1/4
        case 0x3E000000u: return 7;          // 1/8
        default: return 0;
        }
    }
    int foldRound()
    {
        const int n = static_cast<int>(code_.size());
        startRound();
        std::vector<int> reader(n, -1);      // the one instruction that reads the result, n: more than one
        const auto note = [&](int d, int k) {
            if (d >= 0) reader[d] = reader[d] < 0 || reader[d] == k ? k : n;
        };
        for (int k = 0; k < n; ++k)
            for (int s = 0; s < 3; ++s)
                for (int c : code_[k].reads[s])
                    for (int d : writesAt(k, c)) note(d, k);
        for (int c = 0; c < kCells; ++c)
            if (live_[n][c])
                for (int d : writesAt(n, c)) note(d, n);
        const std::vector<int> from = straightPieces();
        std::vector<char> changed(n, 0);
        std::vector<char> atEnd(n, 0);
        for (int c = 0; c < kCells; ++c)
            if (live_[n][c])
                for (int d : writesAt(n, c))
                    if (d >= 0) atEnd[d] = 1;
        const auto scaleOf = [&](const Instr& in) {
            return (words_[in.word + 2] >> NVFX_FP_OP_DST_SCALE_SHIFT) & 7;
        };
        const auto precisionOf = [&](const Instr& in) {
            return (words_[in.word] & NVFX_FP_OP_PRECISION_MASK) >> NVFX_FP_OP_PRECISION_SHIFT;
        };
        // The instructions that make source s of k, each for k alone; empty:
        // not so.
        const auto makersOf = [&](int k, int s, bool scaled) {
            std::vector<int> makers;
            for (int c : code_[k].reads[s]) {
                const auto& w = writesAt(k, c);
                if (w.size() != 1 || w.front() < 0) return std::vector<int>{};
                if (std::find(makers.begin(), makers.end(), w.front()) == makers.end()) makers.push_back(w.front());
            }
            for (int maker : makers) {
                if (reader[maker] != k || changed[maker] || from[k] > maker) return std::vector<int>{};
                const Instr& d = code_[maker];
                if (d.conditional || branch(d) || (words_[d.word] & (NVFX_FP_OP_OUT_SAT | NVFX_FP_OP_COND_WRITE_ENABLE)) ||
                    (!scaled && scaleOf(d) != 0) || precisionOf(d) > NVFX_FP_PRECISION_FP16)
                    return std::vector<int>{};
                // No other source of k may read it.
                for (int o = 0; o < 3; ++o)
                    if (o != s)
                        for (int c : code_[k].reads[o])
                            for (int w : writesAt(k, c))
                                if (w == maker) return std::vector<int>{};
            }
            return makers;
        };
        const auto calculates = [](const Instr& d) {
            return d.op != 0x01 && d.info.lanes != Lanes::Fixed && d.info.arity > 0;
        };
        int removed = 0;
        for (int k = 0; k < n; ++k) {
            const Instr& in = code_[k];
            if (changed[k] || !in.writes || branch(in)) continue;
            uint32_t* hw = &words_[in.word];
            if (in.op == 0x01 && (hw[0] & NVFX_FP_OP_OUT_SAT)) {
                if (hw[0] & NVFX_FP_OP_COND_WRITE_ENABLE) continue;
                if (hw[1] & (NVFX_FP_REG_NEGATE | NVFX_FP_OP_SRC0_ABS)) continue;
                if (scaleOf(in) != 0) continue;
                if (hasBlock(in)) {
                    // A fixed value is limited here.
                    if (uniformOf(in) >= 0) continue;
                    for (size_t l = 0; l < 4; ++l) {
                        uint32_t& v = words_[in.word + 4 + l];
                        const bool number = (v & 0x7F800000u) != 0x7F800000u || (v & 0x007FFFFFu) == 0;
                        if (!number || (v >> 31)) v = 0;
                        else if (v > 0x3F800000u) v = 0x3F800000u;
                    }
                    hw[0] &= ~static_cast<uint32_t>(NVFX_FP_OP_OUT_SAT);
                    changed[k] = 1;
                    folded_ = true;
                    continue;
                }
                const auto makers = makersOf(k, 0, true);   // they scale first, then limit
                if (makers.empty() || !std::all_of(makers.begin(), makers.end(), [&](int d) { return calculates(code_[d]); })) continue;
                for (int d : makers) {
                    words_[code_[d].word] |= NVFX_FP_OP_OUT_SAT;
                    changed[d] = 1;
                }
                hw[0] &= ~static_cast<uint32_t>(NVFX_FP_OP_OUT_SAT);
                changed[k] = 1;
                folded_ = true;
                continue;
            }
            if (in.op != 0x02) continue;
            // k * constant
            if (hasBlock(in) && uniformOf(in) < 0 && scaleOf(in) == 0) {
                const int c = isConstant(hw[1]) ? 0 : 1, other = 1 - c;
                if (isConstant(hw[other + 1])) continue;
                if (hw[c + 1] & (NVFX_FP_REG_NEGATE | (c == 0 ? NVFX_FP_OP_SRC0_ABS : NVFX_FP_OP_SRC1_ABS))) continue;
                int code = -1;
                for (int l = 0; l < 4; ++l)
                    if (in.mask & (1 << l)) {
                        const int v = scaleCode(words_[in.word + 4 + static_cast<size_t>(swizzleOf(hw[c + 1], l))]);
                        code = code < 0 || code == v ? v : 0;
                    }
                const auto makers = code > 0 ? makersOf(k, other, false) : std::vector<int>{};
                // A half register that is scaled up before it is written can
                // leave its range; into a half register k does that anyway.
                if (!makers.empty() && std::all_of(makers.begin(), makers.end(), [&](int d) {
                        return calculates(code_[d]) && (code >= 5 || !code_[d].half || in.half);
                    })) {
                    const bool abs = (hw[other + 1] & (other == 0 ? NVFX_FP_OP_SRC0_ABS : NVFX_FP_OP_SRC1_ABS)) != 0;
                    std::vector<uint32_t> words(hw, hw + 4);
                    words[0] = (words[0] & ~static_cast<uint32_t>(NVFX_FP_OP_OPCODE_MASK)) | (0x01u << NVFX_FP_OP_OPCODE_SHIFT);
                    const uint32_t low = (1u << NVFX_FP_REG_SWZ_X_SHIFT) - 1;
                    const uint32_t operand = NVFX_FP_REG_NEGATE | (0xFFu << NVFX_FP_REG_SWZ_X_SHIFT) | low;
                    words[1] = (words[1] & ~(operand | NVFX_FP_OP_SRC0_ABS)) | (hw[other + 1] & operand) | (abs ? NVFX_FP_OP_SRC0_ABS : 0u);
                    words[2] &= ~(operand | NVFX_FP_OP_SRC1_ABS);
                    // The unused source as an assembler leaves it: an input, lanes in order.
                    words[2] |= (NVFX_FP_REG_TYPE_INPUT << NVFX_FP_REG_TYPE_SHIFT) | (0xE4u << NVFX_FP_REG_SWZ_X_SHIFT);
                    replaced_[k] = std::move(words);
                    for (int d : makers) {
                        words_[code_[d].word + 2] |= static_cast<uint32_t>(code) << NVFX_FP_OP_DST_SCALE_SHIFT;
                        changed[d] = 1;
                    }
                    changed[k] = 1;
                    folded_ = true;
                }
                continue;
            }
        }
        // k / d, for every reader k of the reciprocal d.
        std::vector<std::vector<std::pair<int, int>>> uses(n);   // who reads the result, as which source
        std::vector<char> mixed(n, 0);                           // some read gets it only partly or at the end
        for (int k = 0; k < n; ++k)
            for (int s = 0; s < 3; ++s)
                for (int c : code_[k].reads[s]) {
                    const auto& w = writesAt(k, c);
                    for (int d : w) {
                        if (d < 0) continue;
                        if (w.size() != 1) mixed[d] = 1;
                        if (uses[d].empty() || uses[d].back() != std::make_pair(k, s)) uses[d].push_back({k, s});
                    }
                }
        for (int d = 0; d < n; ++d) {
            const Instr& rcp = code_[d];
            if (!divide_ || rcp.op != 0x1A || branch(rcp) || !rcp.writes || rcp.half || rcp.conditional || hasBlock(rcp) ||
                changed[d] || mixed[d] || uses[d].empty() || atEnd[d])
                continue;
            if ((words_[rcp.word] & (NVFX_FP_OP_OUT_SAT | NVFX_FP_OP_COND_WRITE_ENABLE)) || scaleOf(rcp) != 0 ||
                precisionOf(rcp) > NVFX_FP_PRECISION_FP16)
                continue;
            const uint32_t divisor = words_[rcp.word + 1];
            if (((divisor & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT) != NVFX_FP_REG_TYPE_TEMP) continue;
            bool all = !rcp.reads[0].empty();
            for (size_t u = 0; u < uses[d].size() && all; ++u) {
                const auto [k, s] = uses[d][u];
                all = code_[k].op == 0x02 && s < 2 && !changed[k] && from[k] <= d && !branch(code_[k]) &&
                      (u == 0 || uses[d][u - 1].first != k);
                // All of this source comes from d, and the divisor is the same here.
                for (int c : code_[k].reads[s]) all = all && writesAt(k, c).size() == 1 && writesAt(k, c).front() == d;
                for (int c : rcp.reads[0]) all = all && staysWithout(d, k, c);
            }
            if (!all) continue;
            for (const auto& [k, s] : uses[d]) {
                uint32_t* hw = &words_[code_[k].word];
                const uint32_t abs[2] = {NVFX_FP_OP_SRC0_ABS, NVFX_FP_OP_SRC1_ABS};
                const uint32_t low = (1u << NVFX_FP_REG_SWZ_X_SHIFT) - 1;
                const uint32_t operand = NVFX_FP_REG_NEGATE | (0xFFu << NVFX_FP_REG_SWZ_X_SHIFT) | low;
                const uint32_t top = hw[(1 - s) + 1] & operand, quotient = hw[s + 1];
                const bool topAbs = (hw[(1 - s) + 1] & abs[1 - s]) != 0, allAbs = (quotient & abs[s]) != 0;
                const bool bottomAbs = allAbs || (divisor & NVFX_FP_OP_SRC0_ABS) != 0;
                uint32_t bottom = divisor & low;
                for (int l = 0; l < 4; ++l) setSwizzle(bottom, l, swizzleOf(divisor, 0));
                const bool minus = allAbs ? (quotient & NVFX_FP_REG_NEGATE) != 0
                                          : ((quotient ^ divisor) & NVFX_FP_REG_NEGATE) != 0;
                if (minus) bottom |= NVFX_FP_REG_NEGATE;
                hw[0] = (hw[0] & ~static_cast<uint32_t>(NVFX_FP_OP_OPCODE_MASK)) | (0x3Au << NVFX_FP_OP_OPCODE_SHIFT);
                // The reciprocal had full precision.
                hw[0] &= ~static_cast<uint32_t>(NVFX_FP_OP_PRECISION_MASK);
                hw[1] = (hw[1] & ~(operand | NVFX_FP_OP_SRC0_ABS)) | top | (topAbs ? NVFX_FP_OP_SRC0_ABS : 0u);
                hw[2] = (hw[2] & ~(operand | NVFX_FP_OP_SRC1_ABS)) | bottom | (bottomAbs ? NVFX_FP_OP_SRC1_ABS : 0u);
                changed[k] = 1;
            }
            gone_[d] = changed[d] = 1;
            ++removed;
        }
        return removed;
    }

    // Cell c holds at k what it holds before d, once d is gone: nothing wrote
    // it in between, or d alone did.
    bool staysWithout(int d, int k, int c) const
    {
        if (sameValue(d, k, c)) return true;
        const auto& w = writesAt(k, c);
        return w.size() == 1 && w.front() == d;
    }
    // `ADD R0, 1, -R1; MUL R2, R0, R3` is `MAD R2, -R1, R3, R3`, when every
    // reader of R0 is such a product: the subtraction and its block go.
    int blendRound()
    {
        const int n = static_cast<int>(code_.size());
        startRound();
        std::vector<std::vector<std::pair<int, int>>> uses(n);   // who reads the result, as which source
        std::vector<char> kept(n, 0), changed(n, 0);
        for (int k = 0; k < n; ++k)
            for (int s = 0; s < 3; ++s)
                for (int c : code_[k].reads[s]) {
                    const auto& w = writesAt(k, c);
                    for (int d : w) {
                        if (d < 0) continue;
                        if (w.size() != 1) kept[d] = 1;
                        if (uses[d].empty() || uses[d].back() != std::make_pair(k, s)) uses[d].push_back({k, s});
                    }
                }
        for (int c = 0; c < kCells; ++c)
            if (live_[n][c])
                for (int d : writesAt(n, c))
                    if (d >= 0) kept[d] = 1;
        const std::vector<int> from = straightPieces();
        const uint32_t low = (1u << NVFX_FP_REG_SWZ_X_SHIFT) - 1;
        const uint32_t operand = NVFX_FP_REG_NEGATE | (0xFFu << NVFX_FP_REG_SWZ_X_SHIFT) | low;
        int removed = 0;
        for (int d = 0; d < n; ++d) {
            const Instr& sub = code_[d];
            if (sub.op != 0x03 || branch(sub) || !sub.writes || sub.conditional || kept[d] || changed[d] ||
                uses[d].empty() || !hasBlock(sub) || uniformOf(sub) >= 0)
                continue;
            const uint32_t* dw = &words_[sub.word];
            if ((dw[0] & (NVFX_FP_OP_OUT_SAT | NVFX_FP_OP_COND_WRITE_ENABLE)) || ((dw[2] >> NVFX_FP_OP_DST_SCALE_SHIFT) & 7)) continue;
            const int one = isConstant(dw[1]) ? 0 : 1, part = 1 - one;
            const uint32_t t = dw[part + 1];
            if (isConstant(t) || ((t & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT) != NVFX_FP_REG_TYPE_TEMP) continue;
            if (!(t & NVFX_FP_REG_NEGATE) || (t & kAbsBit[static_cast<size_t>(part)])) continue;
            if (dw[one + 1] & (NVFX_FP_REG_NEGATE | kAbsBit[static_cast<size_t>(one)])) continue;
            bool all = true;
            for (int l = 0; l < 4; ++l)
                if (sub.mask & (1 << l))
                    all = all && words_[sub.word + 4 + static_cast<size_t>(swizzleOf(dw[one + 1], l))] == 0x3F800000u;
            for (size_t u = 0; u < uses[d].size() && all; ++u) {
                const auto [k, s] = uses[d][u];
                const Instr& in = code_[k];
                all = in.op == 0x02 && s < 2 && !changed[k] && from[k] <= d && !branch(in) &&
                      (u == 0 || uses[d][u - 1].first != k) &&
                      !(words_[in.word + 1 + static_cast<size_t>(s)] & kAbsBit[static_cast<size_t>(s)]);
                for (int c : in.reads[s]) all = all && writesAt(k, c).size() == 1 && writesAt(k, c).front() == d;
                for (int c : sub.reads[part]) all = all && staysWithout(d, k, c);
            }
            if (!all) continue;
            for (const auto& [k, s] : uses[d]) {
                const Instr& in = code_[k];
                uint32_t* hw = &words_[in.word];
                const uint32_t was = hw[s + 1], whole = hw[(1 - s) + 1];
                const bool minus = (was & NVFX_FP_REG_NEGATE) != 0;
                uint32_t factor = t & low;
                for (int l = 0; l < 4; ++l) {
                    // A lane this instruction does not write has no meaning: take one it does.
                    int from_ = swizzleOf(was, l);
                    if (!(in.mask & (1 << l)))
                        for (int m = 0; m < 4; ++m)
                            if (in.mask & (1 << m)) { from_ = swizzleOf(was, m); break; }
                    setSwizzle(factor, l, swizzleOf(t, from_));
                }
                if (!minus) factor |= NVFX_FP_REG_NEGATE;
                uint32_t rest = whole & operand;
                if (minus) rest ^= NVFX_FP_REG_NEGATE;
                if (whole & kAbsBit[static_cast<size_t>(1 - s)]) rest |= kAbsBit[2];
                hw[0] = (hw[0] & ~static_cast<uint32_t>(NVFX_FP_OP_OPCODE_MASK)) | (0x04u << NVFX_FP_OP_OPCODE_SHIFT);
                hw[s + 1] = (hw[s + 1] & ~operand) | factor;
                hw[3] = (hw[3] & ~(operand | kAbsBit[2])) | rest;
                changed[k] = 1;
            }
            gone_[d] = changed[d] = 1;
            ++removed;
        }
        return removed;
    }

    // A MOV that does nothing but copy a register.
    bool plainCopy(int i) const
    {
        const Instr& in = code_[i];
        const uint32_t* hw = &words_[in.word];
        if (in.op != 0x01 || !in.writes || in.reads[0].empty() || in.value[0] < 0) return false;
        if (hw[0] & (NVFX_FP_OP_OUT_SAT | NVFX_FP_OP_COND_WRITE_ENABLE)) return false;
        if (hw[1] & (NVFX_FP_REG_NEGATE | NVFX_FP_OP_SRC0_ABS)) return false;
        if ((hw[2] >> NVFX_FP_OP_DST_SCALE_SHIFT) & 7) return false;
        // Into a full register only with full precision: otherwise it rounds,
        // unless what it reads was calculated in half precision.
        const unsigned precision = (hw[0] & NVFX_FP_OP_PRECISION_MASK) >> NVFX_FP_OP_PRECISION_SHIFT;
        const bool fromHalf = (hw[1] & NVFX_FP_REG_SRC_HALF) != 0;
        if (precision != NVFX_FP_PRECISION_FP16 || in.half || fromHalf)
            return precision <= NVFX_FP_PRECISION_FP16;
        for (int c : in.reads[0])
            for (int d : writesAt(i, c)) {
                if (d < 0) return false;
                const Instr& p = code_[d];
                if ((p.info.lanes != Lanes::Componentwise && p.info.lanes != Lanes::Dot) ||
                    (words_[p.word] & NVFX_FP_OP_PRECISION_MASK) >> NVFX_FP_OP_PRECISION_SHIFT != NVFX_FP_PRECISION_FP16)
                    return false;
            }
        return true;
    }

    // Lane `to[l]` of the instruction's result goes to lane l, for l in mask.
    void moveLanes(uint32_t* hw, const Instr& in, int mask, const std::array<int, 4>& to) const
    {
        const int laneSources = in.info.lanes == Lanes::Componentwise ? in.info.arity
                              : in.info.lanes == Lanes::Divide ? 1 : 0;
        int first = 0;
        while (!(mask & (1 << first))) ++first;
        for (int s = 0; s < laneSources; ++s) {
            const uint32_t old = hw[s + 1];
            for (int l = 0; l < 4; ++l)
                setSwizzle(hw[s + 1], l, swizzleOf(old, to[static_cast<size_t>((mask & (1 << l)) ? l : first)]));
        }
        if (in.conditional) {                // one test lane for all (laneFree)
            const uint32_t test = (hw[1] >> NVFX_FP_OP_COND_SWZ_X_SHIFT) & 3;
            hw[1] = (hw[1] & ~(0xFFu << NVFX_FP_OP_COND_SWZ_X_SHIFT)) | (test * 0x55u << NVFX_FP_OP_COND_SWZ_X_SHIFT);
        }
        hw[0] = (hw[0] & ~(0xFu << NVFX_FP_OP_OUTMASK_SHIFT)) | (static_cast<uint32_t>(mask) << NVFX_FP_OP_OUTMASK_SHIFT);
    }
    static void setTarget(uint32_t* hw, bool half, int reg)
    {
        hw[0] = (hw[0] & ~((0x3Fu << NVFX_FP_OP_OUT_REG_SHIFT) | NVFX_FP_OP_OUT_REG_HALF)) |
                (static_cast<uint32_t>(reg) << NVFX_FP_OP_OUT_REG_SHIFT) | (half ? NVFX_FP_OP_OUT_REG_HALF : 0u);
    }
    static void setSource(uint32_t& src, bool half, int reg)
    {
        src = (src & ~((0x3Fu << NVFX_FP_REG_SRC_SHIFT) | NVFX_FP_REG_SRC_HALF)) |
              (static_cast<uint32_t>(reg) << NVFX_FP_REG_SRC_SHIFT) | (half ? NVFX_FP_REG_SRC_HALF : 0u);
    }

    int copyRound()
    {
        const int n = static_cast<int>(code_.size());
        startRound();
        // Who reads what each instruction wrote: (reader, source); reader n is
        // the end of the program.
        std::vector<std::vector<std::pair<int, int>>> readers(n);
        const auto addReader = [&](int d, int k, int s) {
            if (d < 0) return;
            auto& r = readers[d];
            if (r.empty() || r.back() != std::make_pair(k, s)) r.push_back({k, s});
        };
        for (int k = 0; k < n; ++k)
            for (int s = 0; s < 3; ++s)
                for (int c : code_[k].reads[s])
                    for (int d : writesAt(k, c)) addReader(d, k, s);
        for (int c = 0; c < kCells; ++c)
            if (live_[n][c])
                for (int d : writesAt(n, c)) addReader(d, n, 0);
        const std::vector<int> straightFrom = straightPieces();
        const auto fence = [&](int a, int b) {
            for (int k = a; k <= b; ++k)
                if (code_[k].op == 0x3D || code_[k].op == 0x3E) return true;
            return false;
        };
        // Where each lane is taken, and what this round added to it.
        const Bits none(static_cast<size_t>(n) / 64 + 1, 0);
        std::vector<Bits> busy(kCells, none), added(kCells, none);
        for (const Value& v : values_)
            for (int l = 0; l < 4; ++l)
                if (v.lanes & (1 << l)) merge(busy[cellOf(v.half, v.reg, l)], v.at[l]);
        // The cells that share storage with a cell: itself, and those of the
        // other size that overlap it.
        const auto clashes = [&](const std::vector<Bits>& table, int cell, const Bits& at) {
            if (meets(table[cell], at)) return true;
            if (cellHalf(cell)) return meets(table[cellAround(cellReg(cell), cell % 4)], at);
            for (int c : cellsInside(cellReg(cell), cell % 4))
                if (c >= 0 && meets(table[c], at)) return true;
            return false;
        };
        const auto span = [&](int a, int b) {
            Bits r = none;
            for (int p = a; p <= b; ++p) setBit(r, p);
            return r;
        };
        std::vector<char> touched(values_.size(), 0), changed(n, 0);
        const auto valueOf = [&](int d) { return valueOfRoot_[find(d)]; };
        int removed = 0;

        // What nothing reads goes first, whatever it calculates.  Only a
        // texture read stays in a program with alpha kill: it can take the
        // pixel away.
        for (int i = 0; i < n; ++i) {
            const Instr& m = code_[i];
            if (!m.writes || !readers[i].empty() || branch(m) || (keepUnreadFetches_ && readsTexture(m.op))) continue;
            if (words_[m.word] & NVFX_FP_OP_COND_WRITE_ENABLE) continue;
            gone_[i] = changed[i] = 1;
            ++removed;
        }
        if (removed > 0) return removed;

        for (int i = 0; i < n; ++i) {
            const Instr& m = code_[i];
            if (changed[i] || !plainCopy(i)) continue;
            const uint32_t* mw = &words_[m.word];
            const int target = valueOf(i), source = valueOf(m.value[0]);
            if (touched[target] || touched[source]) continue;
            const Value& S = values_[source];
            std::array<int, 4> from{{0, 1, 2, 3}};
            bool inPlace = true;
            for (int l = 0; l < 4; ++l)
                if (m.mask & (1 << l)) {
                    from[l] = swizzleOf(mw[1], l);
                    inPlace &= from[l] == l;
                }
            // It copies a register onto itself.
            if (inPlace && m.half == S.half && m.reg == S.reg) {
                gone_[i] = changed[i] = 1; touched[target] = touched[source] = 1; ++removed;
                continue;
            }
            bool onlyReader = true;          // nothing but this copy reads the value
            for (int d = 0; d < n && onlyReader; ++d)
                if (code_[d].writes && valueOf(d) == source)
                    for (const auto& r : readers[d]) onlyReader &= r.first == i;

            if (!m.conditional && !S.pinned && source != target &&
                rename(i, target, source, from, inPlace, onlyReader, readers, busy, added, clashes, changed)) {
                gone_[i] = changed[i] = 1; touched[target] = touched[source] = 1; ++removed;
                continue;
            }

            // Sink.
            const int w = m.value[0];
            bool single = onlyReader && !S.pinned && source != target && w < i && !changed[w];
            for (int c : m.reads[0]) single = single && writesAt(i, c).size() == 1 && writesAt(i, c).front() == w;
            if (single) {
                const Instr& p = code_[w];
                const uint32_t* pw = &words_[p.word];
                bool ok = !p.conditional && !(pw[0] & NVFX_FP_OP_COND_WRITE_ENABLE) &&
                          p.info.lanes != Lanes::Fixed && !(p.half && !m.half) &&
                          straightFrom[i] <= w && !fence(w, i);
                const Bits later = ok ? span(w + 1, i) : none;
                for (int s = 0; s < 3 && ok; ++s)
                    for (int c : p.reads[s])
                        ok = ok && sameValue(w, i, c) && !clashes(added, c, later) &&
                             !touched[valueOf(p.value[s])];
                if (ok) {
                    uint32_t* hw = &words_[p.word];
                    moveLanes(hw, p, m.mask, from);
                    setTarget(hw, m.half, m.reg);
                    constexpr uint32_t test = (7u << NVFX_FP_OP_COND_SHIFT) | (0xFFu << NVFX_FP_OP_COND_SWZ_X_SHIFT);
                    hw[1] = (hw[1] & ~test) | (mw[1] & test);
                    for (int s = 0; s < 3; ++s)
                        for (int c : p.reads[s]) { merge(busy[c], later); merge(added[c], later); }
                    for (int s = 0; s < 3; ++s)
                        if (p.value[s] >= 0) touched[valueOf(p.value[s])] = 1;
                    moveTo_[w] = i;
                    gone_[i] = changed[i] = changed[w] = 1; touched[target] = touched[source] = 1; ++removed;
                    continue;
                }
            }

            // Forward.
            if (m.conditional || (m.half && !S.half) || readers[i].empty()) continue;
            bool ok = true;
            int last = i;
            for (const auto& [k, s] : readers[i]) {
                ok = ok && k < n && k > i && straightFrom[k] <= i && !changed[k];
                if (!ok) break;
                last = std::max(last, k);
                for (int c : code_[k].reads[s])
                    ok = ok && writesAt(k, c).size() == 1 && writesAt(k, c).front() == i;
                // A fetch that names a lane nobody wrote keeps its copy.
                ok = ok && (!code_[k].info.optional || code_[k].reads[s].size() == distinctLanes(words_[code_[k].word + s + 1]));
                for (int c : m.reads[0]) ok = ok && sameValue(i, k, c);
            }
            if (!ok) continue;
            const Bits later = span(i + 1, last);
            for (int c : m.reads[0]) ok = ok && !clashes(added, c, later);
            if (!ok) continue;
            for (const auto& [k, s] : readers[i]) {
                uint32_t& src = words_[code_[k].word + s + 1];
                const uint32_t old = src;
                int good = 0;                // an entry the instruction does not use may name any lane
                for (int l = 0; l < 4; ++l)
                    if (m.mask & (1 << swizzleOf(old, l))) { good = from[swizzleOf(old, l)]; break; }
                for (int l = 0; l < 4; ++l) {
                    const int lane = swizzleOf(old, l);
                    setSwizzle(src, l, (m.mask & (1 << lane)) ? from[lane] : good);
                }
                setSource(src, S.half, S.reg);
                changed[k] = 1;
            }
            for (int c : m.reads[0]) { merge(busy[c], later); merge(added[c], later); }
            gone_[i] = changed[i] = 1; touched[target] = touched[source] = 1; ++removed;
        }
        for (int i = 0; i < n && removed == 0; ++i)
            if (exchange(i, readers)) { gone_[i] = 1; ++removed; }
        return removed;
    }

    // Exchange: other values that end in the program use the copy's register
    // while the value it reads is calculated.  They leave it, first for that
    // value's register, else for any the program has where they fit.
    template <class Readers>
    bool exchange(int i, const Readers& readers)
    {
        const Instr& m = code_[i];
        if (m.conditional || !plainCopy(i)) return false;
        const int n = static_cast<int>(code_.size());
        const int target = valueOfRoot_[find(i)], source = valueOfRoot_[find(m.value[0])];
        const Value &D = values_[target], &S = values_[source];
        if (source == target || S.pinned || S.half != D.half) return false;
        std::array<int, 4> from{{0, 1, 2, 3}};
        bool inPlace = true, onlyReader = true;
        for (int l = 0; l < 4; ++l)
            if (m.mask & (1 << l)) {
                from[l] = swizzleOf(words_[m.word + 1], l);
                inPlace &= from[l] == l;
            }
        std::vector<std::vector<int>> writers(values_.size());
        for (int d = 0; d < n; ++d)
            if (code_[d].writes) writers[valueOfRoot_[find(d)]].push_back(d);
        for (int d : writers[source])
            for (const auto& r : readers[d]) onlyReader &= r.first == i;
        if (!inPlace && (!onlyReader || !S.laneFree)) return false;

        // A value in a register; lane l holds its lane own[l].
        struct Place { const Value* value; int reg; std::array<int, 4> own; };
        const auto stay = [](const Value& v, int reg) {
            Place p{&v, reg, {{-1, -1, -1, -1}}};
            for (int l = 0; l < 4; ++l) if (v.lanes & (1 << l)) p.own[l] = l;
            return p;
        };
        const auto overlap = [](const Place& a, const Place& b) {
            const bool half = a.value->half;
            if (half == b.value->half ? a.reg != b.reg
                                      : half ? a.reg / 2 != b.reg : b.reg / 2 != a.reg) return false;
            const auto oneBit = [&](int l, int q) {
                if (half == b.value->half) return l == q;
                return half ? cellAround(a.reg, l) == cellOf(false, b.reg, q) : cellAround(b.reg, q) == cellOf(false, a.reg, l);
            };
            for (int l = 0; l < 4; ++l)
                for (int q = 0; q < 4; ++q)
                    if (oneBit(l, q) && a.own[l] >= 0 && b.own[q] >= 0 &&
                        meets(a.value->at[a.own[l]], b.value->at[b.own[q]]))
                        return true;
            return false;
        };
        std::vector<Place> moved{stay(S, D.reg)};
        if (!inPlace)
            for (int l = 0; l < 4; ++l) moved[0].own[l] = (m.mask & (1 << l)) ? from[l] : -1;
        std::vector<char> moves(values_.size(), 0);
        moves[source] = 1;
        for (size_t v = 0; v < values_.size(); ++v) {
            const Value& B = values_[v];
            if (moves[v] || !overlap(moved[0], stay(B, B.reg))) continue;
            if (static_cast<int>(v) == target || B.pinned) return false;
            moves[v] = 1;
            moved.push_back(stay(B, -1));
        }
        int count = 1;                       // full registers in use
        for (const Value& v : values_) count = std::max(count, (v.half ? v.reg / 2 : v.reg) + 1);
        for (size_t a = 1; a < moved.size(); ++a) {
            const bool half = moved[a].value->half;
            bool placed = false;
            const int limit = std::min(half ? 2 * count : count, kIndexLimit);
            for (int reg = -1; reg < limit && !placed; ++reg) {
                if (reg < 0 && (half != S.half || S.reg >= limit)) continue;
                moved[a].reg = reg < 0 ? S.reg : reg;
                placed = true;
                for (size_t b = 0; b < a && placed; ++b) placed = !overlap(moved[a], moved[b]);
                for (size_t v = 0; v < values_.size() && placed; ++v)
                    placed = moves[v] || !overlap(moved[a], stay(values_[v], values_[v].reg));
            }
            if (!placed) return false;
        }
        for (int d : writers[source]) {
            int mask = 0;
            for (int l = 0; l < 4; ++l)
                if (moved[0].own[l] >= 0 && (code_[d].mask & (1 << moved[0].own[l]))) mask |= 1 << l;
            if (mask == 0) return false;
            if (!inPlace) moveLanes(&words_[code_[d].word], code_[d], mask, from);
        }
        for (const Place& p : moved)
            for (int d : writers[static_cast<size_t>(p.value - values_.data())]) {
                setTarget(&words_[code_[d].word], p.value->half, p.reg);
                for (const auto& [k, s] : readers[d])
                    if (k != i) setSource(words_[code_[k].word + s + 1], p.value->half, p.reg);
            }
        return true;
    }

    static size_t distinctLanes(uint32_t src)
    {
        int lanes = 0;
        for (int l = 0; l < 4; ++l) lanes |= 1 << swizzleOf(src, l);
        return static_cast<size_t>((lanes & 1) + (lanes >> 1 & 1) + (lanes >> 2 & 1) + (lanes >> 3 & 1));
    }

    template <class Readers, class Clashes>
    bool rename(int i, int target, int source, const std::array<int, 4>& from, bool inPlace, bool onlyReader,
                const Readers& readers, std::vector<Bits>& busy, std::vector<Bits>& added,
                const Clashes& clashes, std::vector<char>& changed)
    {
        const Value &D = values_[target], &S = values_[source];
        const int n = static_cast<int>(code_.size()), copyMask = code_[i].mask;
        if (S.half != D.half && !(D.half && onlyReader)) return false;
        if (!inPlace && (!onlyReader || !S.laneFree)) return false;
        // The lanes of the target register the value takes, and from which of its own.
        std::array<int, 4> own{{-1, -1, -1, -1}};
        for (int l = 0; l < 4; ++l)
            if (inPlace ? (S.lanes & (1 << l)) != 0 : (copyMask & (1 << l)) != 0) own[l] = inPlace ? l : from[l];
        for (int l = 0; l < 4; ++l)
            if (own[l] >= 0 && clashes(busy, cellOf(D.half, D.reg, l), S.at[own[l]])) return false;
        std::vector<int> writers;
        for (int d = 0; d < n; ++d) {
            if (!code_[d].writes || valueOfRoot_[find(d)] != source) continue;
            if (changed[d]) return false;
            int mask = 0;
            for (int l = 0; l < 4; ++l)
                if (own[l] >= 0 && (code_[d].mask & (1 << own[l]))) mask |= 1 << l;
            if (mask == 0) return false;
            for (const auto& r : readers[d])
                if (r.first != i && (r.first >= n || changed[r.first])) return false;
            writers.push_back(d);
        }
        for (int d : writers) {
            uint32_t* hw = &words_[code_[d].word];
            if (!inPlace) {
                int mask = 0;
                for (int l = 0; l < 4; ++l)
                    if (own[l] >= 0 && (code_[d].mask & (1 << own[l]))) mask |= 1 << l;
                moveLanes(hw, code_[d], mask, from);
            }
            setTarget(hw, D.half, D.reg);
            changed[d] = 1;
            for (const auto& [k, s] : readers[d])
                if (k != i) setSource(words_[code_[k].word + s + 1], D.half, D.reg);
        }
        for (int d : writers)
            for (const auto& r : readers[d]) changed[r.first] = 1;
        for (int l = 0; l < 4; ++l)
            if (own[l] >= 0) {
                merge(busy[cellOf(D.half, D.reg, l)], S.at[own[l]]);
                merge(added[cellOf(D.half, D.reg, l)], S.at[own[l]]);
            }
        return true;
    }

    // Writes the program without the instructions marked gone, the sunk ones
    // at their new place, and keeps loop targets and constant offsets right.
    bool dropMarked()
    {
        const int n = static_cast<int>(code_.size());
        std::vector<int> order;
        std::vector<int> startsAt(n + 1, 0);        // how many stay before instruction i
        std::vector<int> sunk(n, -1);
        for (int w = 0; w < n; ++w)
            if (moveTo_[w] >= 0) sunk[moveTo_[w]] = w;
        for (int i = 0; i < n; ++i) {
            startsAt[i] = static_cast<int>(order.size());
            if (sunk[i] >= 0) order.push_back(sunk[i]);
            else if (!gone_[i] && moveTo_[i] < 0) order.push_back(i);
        }
        startsAt[n] = static_cast<int>(order.size());
        if (order.empty() || (words_[code_[order.back()].word + 2] >> 31)) return false;
        std::vector<uint32_t> out;
        std::vector<uint32_t> wordOf(order.size() + 1, 0);
        std::vector<std::pair<uint32_t, uint32_t>> moved;
        for (size_t k = 0; k < order.size(); ++k) {
            const size_t a = code_[order[k]].word;
            const size_t b = order[k] + 1 < n ? code_[order[k] + 1].word : words_.size();
            wordOf[k] = static_cast<uint32_t>(out.size());
            if (!replaced_[order[k]].empty()) {      // its values are fixed ones: no uniform to follow
                out.insert(out.end(), replaced_[order[k]].begin(), replaced_[order[k]].end());
                out[wordOf[k]] &= ~static_cast<uint32_t>(NVFX_FP_OP_PROGRAM_END);
                continue;
            }
            if (b - a == 8) moved.push_back({static_cast<uint32_t>(a + 4) * 4, static_cast<uint32_t>(out.size() + 4) * 4});
            out.insert(out.end(), words_.begin() + static_cast<std::ptrdiff_t>(a), words_.begin() + static_cast<std::ptrdiff_t>(b));
            out[wordOf[k]] &= ~static_cast<uint32_t>(NVFX_FP_OP_PROGRAM_END);
        }
        out[wordOf[order.size() - 1]] |= NVFX_FP_OP_PROGRAM_END;
        for (size_t k = 0; k < order.size(); ++k) {
            uint32_t* hw = &out[wordOf[k]];
            if (!(hw[2] >> 31) || code_[order[k]].op != 0x03) continue;
            const uint32_t target = hw[3] & 0x7FFFFFFFu;
            int at = n;
            for (int i = 0; i < n; ++i) if (code_[i].word == target) at = i;
            const int place = startsAt[at];
            if (place >= static_cast<int>(order.size()) || place <= static_cast<int>(k) + 1) return false;
            hw[3] = (hw[3] & 0x80000000u) | wordOf[place];
        }
        const auto movedNow = moved;
        if (!started_) {
            constantAt_ = std::move(moved);
        } else {
            std::vector<std::pair<uint32_t, uint32_t>> joined;
            for (const auto& [was, now] : constantAt_)
                for (const auto& [a, b] : moved)
                    if (a == now) joined.push_back({was, b});
            constantAt_ = std::move(joined);
        }
        started_ = true;
        std::map<uint32_t, int> patched;
        for (const auto& [a, b] : movedNow)
            if (const auto at = patched_.find(a); at != patched_.end()) patched[b] = at->second;
        patched_ = std::move(patched);
        words_ = std::move(out);
        return true;
    }
    bool started_ = false;
    bool keepUnreadFetches_ = false;

    static int firstLane(const Value& v)
    {
        int l = 0;
        while (!(v.lanes & (1 << l))) ++l;
        return l;
    }
};

}  // namespace

std::optional<FpReassigned> reassignFragmentRegisters(const std::vector<uint32_t>& diskWords,
                                                      const FpAttributes& attrs)
{
    return Reassign(diskWords, attrs).run();
}

std::optional<FpWithoutCopies> removeFragmentCopies(const std::vector<uint32_t>& diskWords,
                                                    const FpAttributes& attrs, bool keepUnreadFetches,
                                                    int steps, bool move, bool* moveMade, bool* wouldMove)
{
    Reassign step(diskWords, attrs);
    auto out = step.removeCopies(keepUnreadFetches, steps, move, wouldMove != nullptr);
    if (moveMade) *moveMade = step.lanesMoved() > 0;
    if (wouldMove) *wouldMove = step.wouldMove();
    return out;
}

std::optional<FpWithoutCopies> removeFragmentZeroLoads(const std::vector<uint32_t>& diskWords,
                                                       const FpAttributes& attrs)
{
    return Reassign(diskWords, attrs).removeZeroLoads();
}

int fragmentTextureReads(const std::vector<uint32_t>& diskWords)
{
    int reads = 0;
    for (size_t at = 0; at + 4 <= diskWords.size(); at += 4) {
        const uint32_t control = halfswap(diskWords[at]);
        const bool branch = (halfswap(diskWords[at + 2]) >> 31) != 0;
        const uint32_t op = (control & NVFX_FP_OP_OPCODE_MASK) >> NVFX_FP_OP_OPCODE_SHIFT;
        if (!branch && readsTexture(op)) ++reads;
        bool block = false;
        for (size_t s = 1; s <= 3; ++s)
            block |= (halfswap(diskWords[at + s]) & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT == NVFX_FP_REG_TYPE_CONST;
        if (block && !branch) at += 4;
    }
    return reads;
}

int fragmentReadsOfSeveralRegisters(const std::vector<uint32_t>& diskWords)
{
    int count = 0;
    for (size_t at = 0; at + 4 <= diskWords.size(); at += 4) {
        const bool branch = (halfswap(diskWords[at + 2]) >> 31) != 0;
        const uint32_t op = (halfswap(diskWords[at]) & NVFX_FP_OP_OPCODE_MASK) >> NVFX_FP_OP_OPCODE_SHIFT;
        const int sources = branch ? 0 : opInfo(op).arity;
        int first = -1;
        bool several = false, block = false;
        for (int s = 1; s <= 3; ++s) {
            const uint32_t src = halfswap(diskWords[at + static_cast<size_t>(s)]);
            const uint32_t type = (src & NVFX_FP_REG_TYPE_MASK) >> NVFX_FP_REG_TYPE_SHIFT;
            block |= type == NVFX_FP_REG_TYPE_CONST;
            if (s > sources || type != NVFX_FP_REG_TYPE_TEMP) continue;
            const uint32_t name = (src >> NVFX_FP_REG_SRC_SHIFT) & 0x3F;
            const int reg = static_cast<int>((src & NVFX_FP_REG_SRC_HALF) ? name / 2 : name);
            several |= first >= 0 && reg != first;
            first = reg;
        }
        count += several;
        if (block && !branch) at += 4;
    }
    return count;
}

}  // namespace nv40::detail
