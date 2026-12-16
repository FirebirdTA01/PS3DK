/* cell/swcache/pointer.h - a pointer to main memory that works on both sides.
 *
 * On the PPU a Pointer is an ordinary pointer.  On the SPU it grabs the object
 * in the cache, and -> and * wait for its fetch.  It takes 8 bytes on both
 * sides, so it can be a member of a structure that both use.
 *
 * A Pointer that is made from an address or from another Pointer grabs at once.
 * One without an initial value grabs at its first use.  Both release in the
 * destructor.  A member of an object in the cache has no destructor call: an
 * assignment only stores the address there, and the member has to be copied to
 * another Pointer, or grabbed, before its use.
 */
#ifndef __PS3DK_CELL_SWCACHE_POINTER_H__
#define __PS3DK_CELL_SWCACHE_POINTER_H__

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <cell/swcache/define.h>
#include <cell/swcache/types.h>
#ifdef __SPU__
#include <spu_mfcio.h>
#include <cell/swcache/default_cache.h>
#include <cell/swcache/DMA_tag.h>
#endif

#ifdef __cplusplus
namespace cell {
namespace swcache {

#ifdef __SPU__
template <class tCache>
class PointerBase : protected CacheResource<tCache> {
protected:
    uint32_t mEa;               /* main memory address */
    mutable uint32_t mLs;       /* local storage address | IS_LOADING | GRABBED | MADE_HERE */

    static const uint32_t LS_MASK = 0x3ffff;
    static const uint32_t GRABBED = 1u << 20;
    static const uint32_t MADE_HERE = 1u << 21; /* a constructor ran on this SPU */

    PointerBase() : mEa(0), mLs(MADE_HERE) {}

    /* Stores the main memory address without a reference to the object. */
    void setAddress(uint32_t ea)
    {
        unsigned int tag;
        uint32_t original;
        if (ea && ea <= LS_MASK &&
            tCache::query(reinterpret_cast<void *>(ea), 1, tag, original) >= 0)
            ea = original;
        mEa = ea;
    }

    void attach(uint32_t ea, size_t size, unsigned int writable, unsigned int hasVtable)
    {
#if CELL_SWCACHE_SAFE_LV >= 1
        const int known = tCache::registerReference(this);
        (void)known;
        __CELL_SWCACHE_ASSERT(known == CELL_OK, "Pointer %p is grabbed already\n", (void *)this);
#endif
        mEa = ea;
        mLs = (mLs & MADE_HERE) | GRABBED;
        if (!ea)
            return;
        void *ptr = reinterpret_cast<void *>(ea);
        unsigned int tag = DMATag::__next();
        const int ret = tCache::grab(ptr, size, writable, tag, mEa, hasVtable);
        if (ret == static_cast<int>(CELL_SWCACHE_ERROR_NON_CACHED_POINTER)) {
            mEa = ea;           /* an ordinary object in local storage */
            mLs |= ea;
            return;
        }
        __CELL_SWCACHE_ASSERT(ret >= 0, "no cache object for %#x, error %#x\n",
                              (unsigned int)ea, (unsigned int)ret);
        mLs |= reinterpret_cast<uint32_t>(ptr) | (ret & IS_LOADING);
    }

    void detach()
    {
        check();
        if (isCacheObject())
            tCache::release(local());
#if CELL_SWCACHE_SAFE_LV >= 1
        tCache::unregisterReference(this);
#endif
        mLs &= MADE_HERE;
    }

    void *get() const
    {
        check();
        if (mLs & IS_LOADING) {
            tCache::waitForGrab(local());
            mLs &= ~static_cast<uint32_t>(IS_LOADING);
        }
        return local();
    }

    void check() const
    {
        __CELL_SWCACHE_ASSERT(mLs & GRABBED, "Pointer %p is not grabbed\n",
                              (void *)this);
#if CELL_SWCACHE_SAFE_LV >= 1
        __CELL_SWCACHE_ASSERT(tCache::existsReference(const_cast<PointerBase *>(this)),
                              "Pointer %p is a copy without a reference\n", (void *)this);
#endif
    }

    bool isCacheObject() const { return mEa > LS_MASK; }
    void *local() const { return reinterpret_cast<void *>(mLs & LS_MASK); }
};

template <class type, PatchMode tMode = RO_MODE, ClassAttribute tAttr = NO_VTABLE,
          class tCache = DefaultCache<DefaultHeap> >
class Pointer : protected PointerBase<tCache> {
    typedef PointerBase<tCache> Base;
    static const unsigned int WRITABLE = tMode == RW_MODE ? IS_WRITABLE : 0;

    void attachTo(uint32_t ea) { Base::attach(ea, sizeof(type), WRITABLE, tAttr == HAS_VTABLE); }
    void moveTo(uint32_t ea)
    {
        if (Base::mLs & Base::GRABBED) {
            Base::detach();
            attachTo(ea);
        } else {
            Base::setAddress(ea);
        }
    }
    /* The first use of a Pointer that was made without a value. */
    void grabIfNeeded() const
    {
        if ((Base::mLs & (Base::GRABBED | Base::MADE_HERE)) == Base::MADE_HERE)
            const_cast<Pointer *>(this)->grab();
    }
    static uint32_t address(const volatile void *p)
    {
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
    }

public:
    Pointer() {}
    Pointer(type *PPUaddress) { attachTo(address(PPUaddress)); }
    Pointer(const Pointer &pointer) : Base() { attachTo(pointer.__ea()); }
    template <PatchMode m, ClassAttribute a>
    Pointer(const Pointer<type, m, a, tCache> &pointer) { attachTo(pointer.__ea()); }

    ~Pointer()
    {
        if (Base::mLs & Base::GRABBED)
            Base::detach();
    }

    uint32_t __ea() const { return Base::mEa; }

    /* For an instance that came with a copy or a DMA transfer. */
    void grab() { attachTo(Base::mEa); }
    void release() { Base::detach(); }

    void flush()
    {
        grabIfNeeded();
        Base::check();
        if (Base::isCacheObject())
            tCache::flush(Base::get(), DMATag::getSystemDmaTag());
    }

    void setWritable()
    {
        grabIfNeeded();
        Base::check();
        if (Base::isCacheObject())
            tCache::changeToWritable(Base::local());
    }

    Pointer &operator=(const Pointer &pPtr)
    {
        moveTo(pPtr.__ea());
        return *this;
    }
    template <PatchMode m, ClassAttribute a>
    Pointer &operator=(const Pointer<type, m, a, tCache> &pPtr)
    {
        moveTo(pPtr.__ea());
        return *this;
    }
    Pointer &operator=(type *pPtr)
    {
        moveTo(address(pPtr));
        return *this;
    }

    type &operator*() const { return *operator->(); }
    type *operator->() const
    {
        grabIfNeeded();
        return static_cast<type *>(Base::get());
    }

    /* Also the test "if (p)"; an operator bool would make p == 0 ambiguous. */
    operator void *() const { return reinterpret_cast<void *>(Base::mEa); }
#define __CELL_SWCACHE_THIS_EA Base::mEa

#else /* PPU */

class PointerBase {
protected:
    uint32_t mEa;
    uint32_t mLs;               /* used on the SPU */
    PointerBase() : mEa(0), mLs(0) {}
};

template <class type, PatchMode tMode = RO_MODE, ClassAttribute tAttr = NO_VTABLE>
class Pointer : protected PointerBase {
    static uint32_t address(const volatile void *p)
    {
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
    }
    void moveTo(uint32_t ea)
    {
        mEa = ea;
        mLs = 0;
    }
    type *get() const { return reinterpret_cast<type *>(static_cast<uintptr_t>(mEa)); }

public:
    Pointer() {}
    Pointer(type *PPUaddress) { moveTo(address(PPUaddress)); }
    Pointer(const Pointer &pointer) : PointerBase() { moveTo(pointer.mEa); }
    template <PatchMode m, ClassAttribute a>
    Pointer(const Pointer<type, m, a> &pointer) { moveTo(pointer.__ea()); }
    ~Pointer() {}

    uint32_t __ea() const { return mEa; }

    void grab() {}
    void release() {}
    void flush() {}
    void setWritable() {}

    Pointer &operator=(const Pointer &pPtr)
    {
        moveTo(pPtr.mEa);
        return *this;
    }
    Pointer &operator=(type *pPtr)
    {
        moveTo(address(pPtr));
        return *this;
    }

    type &operator*() const { return *get(); }
    type *operator->() const { return get(); }

    /* Also the test "if (p)" and the conversion to void *. */
    operator type *() const { return get(); }
#define __CELL_SWCACHE_THIS_EA mEa
#endif

    Pointer &operator+=(int val)
    {
        moveTo(__CELL_SWCACHE_THIS_EA + val * static_cast<int>(sizeof(type)));
        return *this;
    }
    Pointer &operator-=(int val) { return *this += -val; }
    Pointer &operator++() { return *this += 1; }
    Pointer &operator--() { return *this += -1; }
    Pointer operator++(int)
    {
        Pointer old(*this);
        *this += 1;
        return old;
    }
    Pointer operator--(int)
    {
        Pointer old(*this);
        *this += -1;
        return old;
    }
    Pointer operator+(int val) const
    {
        return Pointer(reinterpret_cast<type *>(static_cast<uintptr_t>(
            __CELL_SWCACHE_THIS_EA + val * static_cast<int>(sizeof(type)))));
    }
    Pointer operator-(int val) const { return *this + -val; }

#undef __CELL_SWCACHE_THIS_EA

#define __CELL_SWCACHE_COMPARE(op)                                            \
    template <class other>                                                    \
    friend bool operator op(const Pointer &a, other *b)                       \
    {                                                                         \
        return a.__ea() op address(b);                                        \
    }                                                                         \
    template <class other>                                                    \
    friend bool operator op(other *a, const Pointer &b)                       \
    {                                                                         \
        return address(a) op b.__ea();                                        \
    }
    __CELL_SWCACHE_COMPARE(==)
    __CELL_SWCACHE_COMPARE(!=)
    __CELL_SWCACHE_COMPARE(<)
    __CELL_SWCACHE_COMPARE(>)
    __CELL_SWCACHE_COMPARE(<=)
    __CELL_SWCACHE_COMPARE(>=)
#undef __CELL_SWCACHE_COMPARE
    /* p == 0 and p == NULL */
    friend bool operator==(const Pointer &a, const type *b) { return a.__ea() == address(b); }
    friend bool operator!=(const Pointer &a, const type *b) { return a.__ea() != address(b); }
    friend bool operator==(const type *a, const Pointer &b) { return address(a) == b.__ea(); }
    friend bool operator!=(const type *a, const Pointer &b) { return address(a) != b.__ea(); }

    /* Grabs a Pointer for the time of a block. */
    class Grab {
        Pointer &mObj;
        int mSetWritable;
        Grab(const Grab &);
        Grab &operator=(const Grab &);
    public:
        Grab(Pointer &obj, int setWritable = 0) : mObj(obj), mSetWritable(setWritable)
        {
            mObj.grab();
        }
        ~Grab()
        {
            if (mSetWritable)
                mObj.setWritable();
            mObj.release();
        }
    };
};

/* Two Pointers to one type, also with different modes. */
#ifdef __SPU__
#define __CELL_SWCACHE_COMPARE(op)                                            \
    template <class type, PatchMode m1, ClassAttribute a1, PatchMode m2,      \
              ClassAttribute a2, class tCache>                                \
    inline bool operator op(const Pointer<type, m1, a1, tCache> &a,           \
                            const Pointer<type, m2, a2, tCache> &b)           \
    {                                                                         \
        return a.__ea() op b.__ea();                                          \
    }
#else
#define __CELL_SWCACHE_COMPARE(op)                                            \
    template <class type, PatchMode m1, ClassAttribute a1, PatchMode m2,      \
              ClassAttribute a2>                                              \
    inline bool operator op(const Pointer<type, m1, a1> &a,                   \
                            const Pointer<type, m2, a2> &b)                   \
    {                                                                         \
        return a.__ea() op b.__ea();                                          \
    }
#endif
__CELL_SWCACHE_COMPARE(==)
__CELL_SWCACHE_COMPARE(!=)
__CELL_SWCACHE_COMPARE(<)
__CELL_SWCACHE_COMPARE(>)
__CELL_SWCACHE_COMPARE(<=)
__CELL_SWCACHE_COMPARE(>=)
#undef __CELL_SWCACHE_COMPARE

} /* namespace swcache */
} /* namespace cell */
#endif /* __cplusplus */

#endif /* __PS3DK_CELL_SWCACHE_POINTER_H__ */
