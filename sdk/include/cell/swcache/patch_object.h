/* cell/swcache/patch_object.h - let an ordinary pointer point into the cache.
 *
 * CELL_SWCACHE_PATCH_OBJECT(type, ptr) reads the object that ptr points to and
 * sets ptr to its place in local storage.  At the end of the block ptr has the
 * main memory address again.  Without _AND_BLOCK, CELL_SWCACHE_WAIT comes
 * before the first access.  On the PPU the macros do nothing.
 */
#ifndef __PS3DK_CELL_SWCACHE_PATCH_OBJECT_H__
#define __PS3DK_CELL_SWCACHE_PATCH_OBJECT_H__

#include <stdint.h>
#include <sys/types.h>

#include <cell/swcache/define.h>
#include <cell/swcache/types.h>

#if defined(__SPU__) && defined(__cplusplus)
#include <cell/dma.h>
#include <cell/swcache/default_cache.h>
#include <cell/swcache/DMA_tag.h>

namespace cell {
namespace swcache {

template <class tCache>
class PatchObjectBase : protected CacheResource<tCache> {
};

template <class tType, PatchMode tMode = RO_MODE, ClassAttribute tAttr = NO_VTABLE,
          class tCache = DefaultCache<DefaultHeap> >
class PatchObject : protected PatchObjectBase<tCache> {
public:
    PatchObject(tType *&ptr, unsigned int n = 1, unsigned int isAutoRelease = 1)
        : mPtr(ptr), mOriginal(0), mLocal(0), mCount(n | (isAutoRelease ? AUTO_RELEASE : 0))
    {
        patch();
    }

    ~PatchObject()
    {
        if (mCount & AUTO_RELEASE)
            release();
    }

    /* For a pointer that got a new value. */
    void repatch()
    {
        release(1);
        patch();
    }

    void release(unsigned int noPointerRevert = 0)
    {
        if (!mLocal)
            return;
        tCache::release(mLocal);
        mLocal = 0;
        if (!noPointerRevert)
            mPtr = reinterpret_cast<tType *>(mOriginal);
    }

    void flush()
    {
        if (mLocal)
            tCache::flush(mLocal, DMATag::getSystemDmaTag());
    }

    static void wait() { DMATag::__waitPending(); }

private:
    static const unsigned int AUTO_RELEASE = 0x80000000u;

    PatchObject(const PatchObject &);
    PatchObject &operator=(const PatchObject &);

    void patch()
    {
        void *ptr = const_cast<void *>(static_cast<const volatile void *>(mPtr));
        unsigned int tag = DMATag::__next();
        const int ret = tCache::grab(ptr, sizeof(tType) * (mCount & ~AUTO_RELEASE),
                                     tMode == RW_MODE ? IS_WRITABLE : 0, tag, mOriginal,
                                     tAttr == HAS_VTABLE);
        if (ret < 0) {
            /* NULL and ordinary local pointers stay as they are */
            __CELL_SWCACHE_ASSERT(
                ret == static_cast<int>(CELL_SWCACHE_ERROR_NULL_POINTER) ||
                    ret == static_cast<int>(CELL_SWCACHE_ERROR_NON_CACHED_POINTER),
                "no cache object for %p, error %#x\n", ptr, (unsigned int)ret);
            return;
        }
        mLocal = ptr;
        mPtr = static_cast<tType *>(ptr);
    }

    tType *&mPtr;
    uint32_t mOriginal;         /* main memory address */
    void *mLocal;               /* the grabbed object, or NULL */
    unsigned int mCount;
};

} /* namespace swcache */
} /* namespace cell */

#define __CELL_SWCACHE_PATCH(type, ptr, mode, attr, n)                        \
    cell::swcache::PatchObject<type, cell::swcache::mode, cell::swcache::attr> \
        ptr##PatchObject(ptr, n)

#define CELL_SWCACHE_PATCH_CONST_OBJECT(type, ptr)                            \
    __CELL_SWCACHE_PATCH(type, ptr, RO_MODE, NO_VTABLE, 1)
#define CELL_SWCACHE_PATCH_OBJECT(type, ptr)                                  \
    __CELL_SWCACHE_PATCH(type, ptr, RW_MODE, NO_VTABLE, 1)
#define CELL_SWCACHE_PATCH_CONST_VCLASS(type, ptr)                            \
    __CELL_SWCACHE_PATCH(type, ptr, RO_MODE, HAS_VTABLE, 1)
#define CELL_SWCACHE_PATCH_VCLASS(type, ptr)                                  \
    __CELL_SWCACHE_PATCH(type, ptr, RW_MODE, HAS_VTABLE, 1)
#define CELL_SWCACHE_PATCH_CONST_ARRAY(type, ptr, n)                          \
    __CELL_SWCACHE_PATCH(type, ptr, RO_MODE, NO_VTABLE, n)
#define CELL_SWCACHE_PATCH_ARRAY(type, ptr, n)                                \
    __CELL_SWCACHE_PATCH(type, ptr, RW_MODE, NO_VTABLE, n)

#define CELL_SWCACHE_PATCH_CONST_OBJECT_AND_BLOCK(type, ptr)                  \
    CELL_SWCACHE_PATCH_CONST_OBJECT(type, ptr); CELL_SWCACHE_WAIT
#define CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(type, ptr)                        \
    CELL_SWCACHE_PATCH_OBJECT(type, ptr); CELL_SWCACHE_WAIT
#define CELL_SWCACHE_PATCH_CONST_ARRAY_AND_BLOCK(type, ptr, n)                \
    CELL_SWCACHE_PATCH_CONST_ARRAY(type, ptr, n); CELL_SWCACHE_WAIT
#define CELL_SWCACHE_PATCH_ARRAY_AND_BLOCK(type, ptr, n)                      \
    CELL_SWCACHE_PATCH_ARRAY(type, ptr, n); CELL_SWCACHE_WAIT

#define CELL_SWCACHE_REPATCH(ptr)           ptr##PatchObject.repatch()
#define CELL_SWCACHE_REPATCH_AND_BLOCK(ptr)                                   \
    do { ptr##PatchObject.repatch(); CELL_SWCACHE_WAIT; } while (0)
#define CELL_SWCACHE_FLUSH(ptr)             ptr##PatchObject.flush()
#define CELL_SWCACHE_RELEASE(ptr)           ptr##PatchObject.release()
#define CELL_SWCACHE_WAIT                   cell::swcache::DMATag::__waitPending()

#elif !defined(__SPU__)

#define CELL_SWCACHE_PATCH_CONST_OBJECT(type, ptr)                  ((void)(ptr))
#define CELL_SWCACHE_PATCH_CONST_OBJECT_AND_BLOCK(type, ptr)        ((void)(ptr))
#define CELL_SWCACHE_PATCH_OBJECT(type, ptr)                        ((void)(ptr))
#define CELL_SWCACHE_PATCH_OBJECT_AND_BLOCK(type, ptr)              ((void)(ptr))
#define CELL_SWCACHE_PATCH_CONST_VCLASS(type, ptr)                  ((void)(ptr))
#define CELL_SWCACHE_PATCH_VCLASS(type, ptr)                        ((void)(ptr))
#define CELL_SWCACHE_PATCH_CONST_ARRAY(type, ptr, n)                ((void)(ptr))
#define CELL_SWCACHE_PATCH_CONST_ARRAY_AND_BLOCK(type, ptr, n)      ((void)(ptr))
#define CELL_SWCACHE_PATCH_ARRAY(type, ptr, n)                      ((void)(ptr))
#define CELL_SWCACHE_PATCH_ARRAY_AND_BLOCK(type, ptr, n)            ((void)(ptr))
#define CELL_SWCACHE_REPATCH(ptr)                                   ((void)(ptr))
#define CELL_SWCACHE_REPATCH_AND_BLOCK(ptr)                         ((void)(ptr))
#define CELL_SWCACHE_FLUSH(ptr)                                     ((void)(ptr))
#define CELL_SWCACHE_RELEASE(ptr)                                   ((void)(ptr))
#define CELL_SWCACHE_WAIT                                           ((void)0)

#endif

#endif /* __PS3DK_CELL_SWCACHE_PATCH_OBJECT_H__ */
