#ifndef RSX_CG_COMPILER_NV40_FP_LIVE_H
#define RSX_CG_COMPILER_NV40_FP_LIVE_H

#include <array>
#include <cstdint>

namespace nv40::detail
{

// One bit per register lane at one point in a fragment program.
class FpLiveCells
{
public:
    static constexpr int count = 512;

    bool operator[](int c) const { return (words_[c / 64] & bit(c)) != 0; }
    void set(int c) { words_[c / 64] |= bit(c); }
    void reset(int c) { words_[c / 64] &= ~bit(c); }

    void merge(const FpLiveCells& other)
    {
        for (int i = 0; i < count / 64; ++i) words_[i] |= other.words_[i];
    }

    bool operator!=(const FpLiveCells& other) const { return words_ != other.words_; }
    bool empty() const { return words_ == Words{}; }

    template<class Visit>
    void forEach(Visit visit) const
    {
        // Clear the lowest set bit of a local copy each time, in cell order.
        for (int i = 0; i < count / 64; ++i)
            for (uint64_t w = words_[i]; w; w &= w - 1)
                visit(i * 64 + firstBit(w));
    }

private:
    using Words = std::array<uint64_t, count / 64>;
    Words words_{};

    static uint64_t bit(int c) { return uint64_t{1} << (c % 64); }

    static int firstBit(uint64_t w)   // w is nonzero
    {
#if defined(__GNUC__) || defined(__clang__)
        return __builtin_ctzll(w);
#else
        int n = 0;
        while (!(w & 1)) { w >>= 1; ++n; }
        return n;
#endif
    }
};

} // namespace nv40::detail

#endif
