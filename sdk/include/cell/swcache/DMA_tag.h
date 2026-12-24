/* cell/swcache/DMA_tag.h - DMA tags and transfers of the software cache (SPU).
 *
 * DMATag hands out MFC tags in turn.  One tag (31 by default) is kept for
 * write-backs of the cache itself.  A program that uses tags of its own takes
 * them out of the pool with reserveChannels().
 */
#ifndef __PS3DK_CELL_SWCACHE_DMA_TAG_H__
#define __PS3DK_CELL_SWCACHE_DMA_TAG_H__

#include <stdbool.h>
#include <stdint.h>

#include <cell/swcache/define.h>

#if defined(__SPU__) && defined(__cplusplus)
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <cell/dma.h>

namespace cell {
namespace swcache {

class DMATag {
public:
    static int initialize(unsigned int dmaTag = 31)
    {
        if (dmaTag > 31)
            return CELL_SWCACHE_ERROR_INVAL;
        State &s = state();
        s.system = dmaTag;
        s.pool = ~(1u << dmaTag);
        s.last = 31;
        s.pending = 0;
        s.ready = 1;
        return CELL_OK;
    }

    /* Waits for every transfer that the cache started with its own tags. */
    static int finalize()
    {
        State &s = state();
        if (!s.ready)
            return CELL_SWCACHE_ERROR_PERM;
        __wait(s.pool | (1u << s.system));
        s.pending = 0;
        s.ready = 0;
        return CELL_OK;
    }

    static void reserveChannels(unsigned int channelsBitfield)
    {
        state().pool &= ~channelsBitfield;
    }

    static void reserveChannel(unsigned int channelsBitfield)
    {
        reserveChannels(channelsBitfield);
    }

    static unsigned int getSystemDmaTag() { return state().system; }

    /* The next tag of the pool, or the system tag when all are reserved. */
    static unsigned int __next()
    {
        State &s = state();
        __CELL_SWCACHE_ASSERT(s.ready, "DMATag::initialize() was not called\n");
        if (!s.pool)
            return s.system;
        do
            s.last = (s.last + 1) & 31;
        while (!(s.pool & (1u << s.last)));
        return s.last;
    }

    /* Fetches whose end nobody has waited for yet. */
    static void __addPending(unsigned int tag) { state().pending |= 1u << tag; }
    static void __waitPending()
    {
        State &s = state();
        if (s.pending)
            __wait(s.pending);
        s.pending = 0;
    }

    typedef void (*__YieldFunc)();
    static void __setYield(__YieldFunc func) { state().yield = func; }

    static void __wait(unsigned int mask)
    {
        State &s = state();
        if (s.yield) {
            while ((cellDmaWaitTagStatusImmediate(mask) & mask) != mask)
                s.yield();
        } else {
            CELL_SWCACHE_DMA_WAIT_TAG_STATUS_ALL(mask);
        }
    }

    /* Read [ea, ea + size).  ls and ea have the same low four bits, and the
     * whole 16-byte lines around the object belong to the buffer. */
    static void __get(void *ls, uint32_t ea, uint32_t size, unsigned int tag)
    {
        uint32_t to = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ls)) & ~15u;
        uint32_t left = ((ea & 15) + size + 15) & ~15u;
        ea &= ~15u;
        while (left) {
            const uint32_t n = left > 16384 ? 16384 : left;
            mfc_get(reinterpret_cast<volatile void *>(to), ea, n, tag, 0, 0);
            to += n;
            ea += n;
            left -= n;
        }
#ifdef _DEBUG
        __wait(1u << tag);
#endif
    }

    /* Write exactly [ea, ea + size), never a byte of a neighbour. */
    static void __put(const void *ls, uint32_t ea, uint32_t size, unsigned int tag)
    {
        uint32_t from = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ls));
        while (size) {
            uint32_t n;
            if (!(ea & 15) && size >= 16) {
                n = size & ~15u;
                if (n > 16384)
                    n = 16384;
            } else {
                n = 8;
                while (n > size || (ea & (n - 1)))
                    n >>= 1;
            }
            mfc_put(reinterpret_cast<volatile void *>(from), ea, n, tag, 0, 0);
            from += n;
            ea += n;
            size -= n;
        }
#ifdef _DEBUG
        __wait(1u << tag);
#endif
    }

private:
    struct State {
        unsigned int pool;      /* tags that __next() may return */
        unsigned int system;
        unsigned int last;
        unsigned int pending;
        unsigned int ready;
        __YieldFunc yield;
    };

    static State &state()
    {
        static State s;
        return s;
    }
};

/* Base of the cache users: the tags and the yield function of SPU fibers. */
class Resource : protected DMATag {
public:
    typedef void (*FuncPtr)();
    static void registerYieldFunc(FuncPtr pYieldFunc) { __setYield(pYieldFunc); }
};

/* Initializes and finalizes the tags and a cache together. */
template <class tCache>
class CacheResource : protected Resource {
public:
    static __attribute__((noinline)) int initialize(void *pMemory, size_t size)
    {
        DMATag::initialize();
        return tCache::initialize(pMemory, size);
    }

    static __attribute__((noinline)) int finalize(unsigned int dmaTag = ~0u)
    {
        const unsigned int tag = dmaTag == ~0u ? getSystemDmaTag() : dmaTag;
        const int ret = tCache::finalize(tag);
        if (ret)
            return ret;
        /* DMATag waits for its own tags; the caller's may be a reserved one. */
        __wait(1u << tag);
        return DMATag::finalize();
    }
};

} /* namespace swcache */
} /* namespace cell */
#endif

#endif /* __PS3DK_CELL_SWCACHE_DMA_TAG_H__ */
