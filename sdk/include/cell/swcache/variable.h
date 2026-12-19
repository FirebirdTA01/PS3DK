/* cell/swcache/variable.h - an object of main memory copied to the stack.
 *
 * Variable needs no cache.  Two Variables of one address are two copies.  With
 * RW_MODE the destructor writes the copy back and waits.
 */
#ifndef __PS3DK_CELL_SWCACHE_VARIABLE_H__
#define __PS3DK_CELL_SWCACHE_VARIABLE_H__

#include <stdint.h>
#include <string.h>

#include <cell/swcache/define.h>
#include <cell/swcache/types.h>
#ifdef __SPU__
#include <cell/dma.h>
#include <cell/swcache/default_cache.h>
#include <cell/swcache/DMA_tag.h>
#endif

#ifdef __cplusplus
namespace cell {
namespace swcache {

template <class type, enum PatchMode tMode = RO_MODE>
class Variable
#ifdef __SPU__
    : protected DMATag
#endif
{
public:
    Variable() : mEa(0), mState(0) {}
    Variable(type *PPUaddress) : mEa(reinterpret_cast<uintptr_t>(PPUaddress)), mState(0) { load(); }
    Variable(Variable &var) : mEa(var.mEa), mState(0) { load(); }

    ~Variable()
    {
        finishLoad();
        flush();
    }

    void flush()
    {
        if (tMode != RW_MODE || !mEa)
            return;
        finishLoad();
#ifdef __SPU__
        if (mEa > 0x3ffff) {
            const unsigned int tag = DMATag::__next();
            DMATag::__put(data(), static_cast<uint32_t>(mEa), sizeof(type), tag);
            DMATag::__wait(1u << tag);
            return;
        }
#endif
        memcpy(reinterpret_cast<void *>(mEa), data(), sizeof(type));
    }

    type &operator*()
    {
        finishLoad();
        return *static_cast<type *>(data());
    }
    type *operator->()
    {
        finishLoad();
        return static_cast<type *>(data());
    }

    operator bool() const { return mEa != 0; }
    operator void *() const { return reinterpret_cast<void *>(mEa); }

private:
    Variable &operator=(const Variable &);

    /* The copy keeps the low four address bits of the original. */
    void *data() { return mBuffer + (mEa & 15); }

    void load()
    {
        if (!mEa)
            return;
#ifdef __SPU__
        if (mEa > 0x3ffff) {
            const unsigned int tag = DMATag::__next();
            mState = 1 + tag;
            DMATag::__get(data(), static_cast<uint32_t>(mEa), sizeof(type), tag);
            return;
        }
#endif
        memcpy(data(), reinterpret_cast<const void *>(mEa), sizeof(type));
    }

    void finishLoad()
    {
#ifdef __SPU__
        if (mState) {
            DMATag::__wait(1u << (mState - 1));
            mState = 0;
        }
#endif
    }

    char mBuffer[(sizeof(type) + 15 + 15) & ~static_cast<size_t>(15)]
        __attribute__((aligned(16)));
    uintptr_t mEa;
    unsigned int mState;        /* 1 + tag while the fetch runs */
};

} /* namespace swcache */
} /* namespace cell */
#endif /* __cplusplus */

#endif /* __PS3DK_CELL_SWCACHE_VARIABLE_H__ */
