/* cell/swcache/default_cache.h - heap and cache in local storage (SPU).
 *
 * A cached object is one block of the heap:
 *
 *     record (16 bytes) | object, with the low four address bits of its
 *                       | main memory address
 *
 * The directory has 16-way sets.  An entry holds the main memory address, the
 * record, a reference count and the states IS_LOADING and IS_WRITABLE.  An
 * object without a reference stays cached until its space is needed; it is
 * written back then, if it is writable.
 *
 * grabWithNoAlloc() enters an object that the program put into a buffer of its
 * own.  Only its record is a heap block.
 */
#ifndef __PS3DK_CELL_SWCACHE_DEFAULT_CACHE_H__
#define __PS3DK_CELL_SWCACHE_DEFAULT_CACHE_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cell/swcache/define.h>
#include <cell/swcache/types.h>
#include <cell/swcache/cam.h>
#include <cell/swcache/DMA_tag.h>
#include <cell/swcache/patch_vtable.h>

#if defined(__SPU__) && defined(__cplusplus)
#include <string.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <cell/dma.h>

namespace cell {
namespace swcache {

/* First-fit heap.  Every block starts with a 16-byte header, so all returned
 * addresses are 16-byte aligned. */
class DefaultHeap {
public:
    static __attribute__((noinline)) int initialize(void *pHeap, size_t sizeHeap)
    {
        if (!pHeap)
            return CELL_SWCACHE_ERROR_NULL_POINTER;
        if (reinterpret_cast<uintptr_t>(pHeap) & 15)
            return CELL_SWCACHE_ERROR_ALIGN;
        State &s = state();
        s.begin = static_cast<char *>(pHeap);
        s.end = s.begin + (sizeHeap & ~static_cast<size_t>(15));
        if (s.end - s.begin >= static_cast<ptrdiff_t>(2 * sizeof(Block))) {
            Block *b = first();
            b->size = static_cast<uint32_t>(s.end - s.begin);
            b->used = 0;
        } else {
            s.end = s.begin;
        }
        return CELL_OK;
    }

    static __attribute__((noinline)) void finalize()
    {
        state().begin = state().end = 0;
    }

    /* NULL when no free area is large enough. */
    static __attribute__((noinline)) void *malloc(size_t size)
    {
        if (size > 0x40000)
            return 0;
        const uint32_t need = blockSize(size);
        for (Block *b = first(); b != last(); b = next(b)) {
            if (b->used)
                continue;
            /* join the free blocks that follow */
            for (Block *n = next(b); n != last() && !n->used; n = next(b))
                b->size += n->size;
            if (b->size < need)
                continue;
            split(b, need);
            b->used = 1;
            return b + 1;
        }
        return 0;
    }

    /* Makes an area smaller; it stays where it is. */
    static void *realloc(void *ptr, size_t size)
    {
        Block *b = block(ptr);
        __CELL_SWCACHE_ASSERT(blockSize(size) <= b->size,
                              "DefaultHeap::realloc() to a larger size\n");
        split(b, blockSize(size));
        return ptr;
    }

    static void free(void *ptr)
    {
        if (ptr)
            block(ptr)->used = 0;
    }

    /* Joins two neighbouring areas and returns the usable size. */
    static size_t coalesce(void *ptr1, void *ptr2)
    {
        __CELL_SWCACHE_ASSERT(isContiguous(ptr1, ptr2),
                              "DefaultHeap::coalesce() of separate areas\n");
        Block *a = block(ptr1 < ptr2 ? ptr1 : ptr2);
        a->size += next(a)->size;
        return a->size - sizeof(Block);
    }

    static unsigned int isAllocated(void *ptr)
    {
        for (Block *b = first(); b != last(); b = next(b))
            if (b + 1 == ptr)
                return b->used;
        return 0;
    }

    static int isContiguous(void *ptr1, void *ptr2)
    {
        return next(block(ptr1)) == block(ptr2) || next(block(ptr2)) == block(ptr1);
    }

private:
    struct Block {
        uint32_t size;          /* with this header */
        uint32_t used;
        uint32_t reserved[2];
    } __attribute__((aligned(16)));

    struct State {
        char *begin;
        char *end;
    };

    static State &state()
    {
        static State s;
        return s;
    }

    static Block *first() { return reinterpret_cast<Block *>(state().begin); }
    static Block *last() { return reinterpret_cast<Block *>(state().end); }
    static Block *block(void *ptr) { return static_cast<Block *>(ptr) - 1; }
    static Block *next(Block *b)
    {
        return reinterpret_cast<Block *>(reinterpret_cast<char *>(b) + b->size);
    }
    static uint32_t blockSize(size_t size)
    {
        return static_cast<uint32_t>(((size ? size : 1) + 15) & ~static_cast<size_t>(15)) +
               sizeof(Block);
    }
    static void split(Block *b, uint32_t need)
    {
        if (b->size < need + 2 * sizeof(Block))
            return;
        const uint32_t rest = b->size - need;
        b->size = need;
        next(b)->size = rest;
        next(b)->used = 0;
    }
};

template <class tHeap = DefaultHeap, unsigned int tDirSize = 4,
          unsigned int tRefDirSize = 5>
class DefaultCache {
    struct Set {
        uint32_t ea[16];        /* 0: the entry is free */
        uint32_t info[16];      /* record | states | references << REFCOUNT_SA */
        uint8_t tag[16];        /* DMA tag of the fetch */
    } __attribute__((aligned(16)));

public:
    enum {
        SIZE_OF_DIR = 144 * (1 << tDirSize),
        MAX_DIR_ENTRY = 16 * (1 << tDirSize),
        SIZE_OF_REF_DIR = CELL_SWCACHE_SAFE_LV >= 1 ? 32 * (1 << tRefDirSize) : 0
    };

    /* The record of a cached object. */
    class MemBlockHeader {
    public:
        /* Record of the object at a local storage address, or NULL. */
        static MemBlockHeader *getHeader(void *ptr)
        {
            return findRecord(address(ptr));
        }

        /* Gives back one reference.  The last one also ends the caching: a
         * writable object is written back with the tag, and the program waits
         * for that tag before it uses the buffer for something else. */
        __attribute__((noinline)) void releaseObject(unsigned int dmaTag)
        {
            MemBlockHeader *self = this;
            __asm__("" : "+r"(self));
            if (!self)
                return;
            uint32_t &info = self->info();
            waitFetch(self);
            info -= ONE_REFERENCE;
            if (info >> REFCOUNT_SA)
                return;
            const bool kicked = writeBack(self, dmaTag);
            if (kicked && !self->external)
                DMATag::__wait(1u << dmaTag);
            drop(self);
        }

    private:
        friend class DefaultCache;
        uint32_t ls;
        uint32_t size;
        uint32_t orgVtab;       /* PPU table while the SPU table is set */
        uint16_t index;
        uint16_t external;      /* the object is in a buffer of the program */

        uint32_t &ea() const { return dir()[index >> 4].ea[index & 15]; }
        uint32_t &info() const { return dir()[index >> 4].info[index & 15]; }
        uint8_t &tag() const { return dir()[index >> 4].tag[index & 15]; }
    } __attribute__((aligned(16)));

    static __attribute__((noinline)) int initialize(void *pMemory, size_t size)
    {
        const size_t tables = static_cast<size_t>(SIZE_OF_DIR) + SIZE_OF_REF_DIR;
        if (!pMemory)
            return CELL_SWCACHE_ERROR_NULL_POINTER;
        if (reinterpret_cast<uintptr_t>(pMemory) & 15)
            return CELL_SWCACHE_ERROR_ALIGN;
        if (size < tables)
            return CELL_SWCACHE_ERROR_NOMEM;
        memset(pMemory, 0, tables);
        State &s = state();
        s.dir = static_cast<Set *>(pMemory);
        s.refs = reinterpret_cast<uint32_t *>(static_cast<char *>(pMemory) + SIZE_OF_DIR);
        s.cursor = 0;
        s.externals = 0;
        return tHeap::initialize(static_cast<char *>(pMemory) + tables, size - tables);
    }

    /* Writes every writable object back.  Does not wait for the end. */
    static __attribute__((noinline)) int finalize(unsigned int dmaTag, unsigned int force = 0)
    {
        (void)force;
        for (unsigned int i = 0; i < MAX_DIR_ENTRY; i++)
            if (MemBlockHeader *r = recordAt(i))
                writeBack(r, dmaTag);
        tHeap::finalize();
        state().dir = 0;
        return CELL_OK;
    }

    /* Stops the program when an object was grabbed and not released. */
    static __attribute__((noinline)) void finalCheck()
    {
        for (unsigned int i = 0; i < MAX_DIR_ENTRY; i++)
            __CELL_SWCACHE_ASSERT(!(dir()[i >> 4].info[i & 15] >> REFCOUNT_SA),
                                  "object %#x was not released\n",
                                  (unsigned int)dir()[i >> 4].ea[i & 15]);
    }

    static __attribute__((noinline)) int grab(void *&ptr, size_t size,
                                              unsigned int needWriteBack,
                                              unsigned int &dmaTag, uint32_t &ea,
                                              unsigned int hasVtable = 0,
                                              unsigned int noCacheCheck = 0)
    {
        const uint32_t p = address(ptr);
        if (!p)
            return CELL_SWCACHE_ERROR_NULL_POINTER;
        MemBlockHeader *r = 0;
        uint32_t objectEa = p;
        if (p < LS_SIZE) {
            r = findRecord(p);
            if (!r)
                return CELL_SWCACHE_ERROR_NON_CACHED_POINTER;
            objectEa = r->ea();
        } else if (!noCacheCheck) {
            r = findEa(p);
        }
        if (r) {
            const int ret = hit(r, size, needWriteBack, hasVtable);
            if (ret) {
                if (ret > 0) {
                    ptr = local(r->ls);
                    dmaTag = r->tag();
                    ea = objectEa;
                }
                return ret;
            }
            /* The cached object is shorter and nobody uses it: read it anew. */
            evict(r);
        }

        uint32_t orgVtab = 0;
        Vtab *vtab = 0;
        if (hasVtable) {
            vec_uint4 line;
            DMATag::__get(&line, objectEa, 4, dmaTag);
            DMATag::__wait(1u << dmaTag);
            orgVtab = spu_extract(line, (objectEa & 15) >> 2);
            uint32_t classSize;
            vtab = ClassIdTabHeader::__find(orgVtab, classSize);
            if (!vtab)
                return CELL_SWCACHE_ERROR_VTAB;
            if (size < classSize)
                size = classSize;
        }

        int states = NOT_CACHED;
        const uint32_t offset = objectEa & 15;
        const size_t total = sizeof(MemBlockHeader) + ((offset + size + 15) & ~static_cast<size_t>(15));
        void *block;
        while (!(block = tHeap::malloc(total))) {
            const int kicked = evictOne(0, MAX_DIR_ENTRY);
            if (kicked < 0)
                return CELL_SWCACHE_ERROR_NOMEM;
            states |= kicked;
        }
        const int index = newEntry(objectEa, states);
        if (index < 0) {
            tHeap::free(block);
            return CELL_SWCACHE_ERROR_NO_HTAB;
        }
        r = static_cast<MemBlockHeader *>(block);
        r->ls = address(r + 1) + offset;
        r->size = static_cast<uint32_t>(size);
        r->orgVtab = 0;
        r->external = 0;
        enter(r, index, objectEa, needWriteBack & IS_WRITABLE, dmaTag);
        fetch(r);
        if (hasVtable) {
            waitFetch(r);
            r->orgVtab = orgVtab;
            *word(r->ls) = address(vtab);
        }
        __CELL_SWCACHE_DPRINTF("read %#x to %#x, size %u, tag %u\n", (unsigned int)objectEa,
                               (unsigned int)r->ls, (unsigned int)size, dmaTag);
        ptr = local(r->ls);
        ea = objectEa;
        return states | (r->info() & (IS_LOADING | IS_WRITABLE));
    }

    static __attribute__((noinline)) int grabWithNoAlloc(void *&ptr, uint32_t ea,
                                                         size_t size,
                                                         unsigned int needWriteBack,
                                                         unsigned int &dmaTag,
                                                         unsigned int hasVtable = 0)
    {
        const uint32_t p = address(ptr);
        if (!p || !ea)
            return CELL_SWCACHE_ERROR_NULL_POINTER;
        if (ea < LS_SIZE)
            return CELL_SWCACHE_ERROR_INVAL;
        if ((p ^ ea) & 15)
            return CELL_SWCACHE_ERROR_ALIGN;
        MemBlockHeader *r = findEa(ea);
        if (r) {
            const int ret = hit(r, size, needWriteBack, hasVtable);
            if (ret) {
                if (ret > 0) {
                    ptr = local(r->ls);
                    dmaTag = r->tag();
                }
                return ret;
            }
            evict(r);
        }

        uint32_t orgVtab = 0;
        Vtab *vtab = 0;
        if (hasVtable) {
            uint32_t classSize;
            orgVtab = *word(p);
            vtab = ClassIdTabHeader::__find(orgVtab, classSize);
            /* The buffer cannot grow to the size of a derived class. */
            if (!vtab)
                return CELL_SWCACHE_ERROR_VTAB;
        }
        int states = NOT_CACHED;
        void *block;
        while (!(block = tHeap::malloc(sizeof(MemBlockHeader))))
            if (evictOne(0, MAX_DIR_ENTRY) < 0)
                return CELL_SWCACHE_ERROR_NOMEM;
        const int index = newEntry(ea, states);
        if (index < 0) {
            tHeap::free(block);
            return CELL_SWCACHE_ERROR_NO_HTAB;
        }
        r = static_cast<MemBlockHeader *>(block);
        r->ls = p;
        r->size = static_cast<uint32_t>(size);
        r->orgVtab = orgVtab;
        r->external = 1;
        state().externals++;
        enter(r, index, ea, needWriteBack & IS_WRITABLE, dmaTag);
        if (hasVtable)
            *word(p) = address(vtab);
        return NOT_CACHED | (r->info() & IS_WRITABLE);
    }

    /* The object with IS_LOADING in the address while its fetch runs. */
    static void *grabIfCached(void *ptr, unsigned int needWriteBack, uint32_t *pEa = 0)
    {
        MemBlockHeader *r = find(address(ptr));
        if (!r)
            return 0;
        r->info() = (r->info() + ONE_REFERENCE) | (needWriteBack & IS_WRITABLE);
        if (pEa)
            *pEa = r->ea();
        return local(r->ls | (r->info() & IS_LOADING));
    }

    static int query(void *ptr, size_t size, unsigned int &dmaTag, uint32_t &ea)
    {
        (void)size;
        const uint32_t p = address(ptr);
        if (!p)
            return CELL_SWCACHE_ERROR_NULL_POINTER;
        const MemBlockHeader *r = find(p);
        if (!r) {
            if (p < LS_SIZE)
                return CELL_SWCACHE_ERROR_NON_CACHED_POINTER;
            ea = p;
            return NOT_CACHED;
        }
        dmaTag = r->tag();
        ea = r->ea();
        return CACHED | (r->info() & (IS_LOADING | IS_WRITABLE));
    }

    static int waitForGrab(void *ptr)
    {
        MemBlockHeader *r;
        const int ret = lookup(ptr, r);
        if (ret)
            return ret == static_cast<int>(CELL_SWCACHE_ERROR_INVAL)
                       ? static_cast<int>(CELL_SWCACHE_ERROR_NON_CACHED_POINTER) : ret;
        return waitFetch(r) ? static_cast<int>(DMA_COMPLETED) : CELL_OK;
    }

    static int verifyGrab(void *ptr)
    {
        MemBlockHeader *r;
        const int ret = lookup(ptr, r);
        if (ret)
            return ret == static_cast<int>(CELL_SWCACHE_ERROR_INVAL)
                       ? static_cast<int>(CELL_SWCACHE_ERROR_NON_CACHED_POINTER) : ret;
        if (!(r->info() & IS_LOADING))
            return CELL_OK;
        if (!(cellDmaWaitTagStatusImmediate(1u << r->tag()) & (1u << r->tag())))
            return IS_LOADING;
        r->info() &= ~static_cast<uint32_t>(IS_LOADING);
        return CELL_OK;
    }

    static __attribute__((noinline)) int release(void *ptr, unsigned int noErrorCheck = 0)
    {
        MemBlockHeader *r;
        const int ret = lookup(ptr, r);
        if (ret)
            return noErrorCheck ? CELL_OK : ret;
        __CELL_SWCACHE_ASSERT(r->info() >> REFCOUNT_SA, "object %#x released twice\n",
                              (unsigned int)r->ea());
        waitFetch(r);
        r->info() -= ONE_REFERENCE;
        return CELL_OK;
    }

    static int changeToWritable(void *ptr)
    {
        MemBlockHeader *r;
        const int ret = lookup(ptr, r);
        if (!ret)
            r->info() |= IS_WRITABLE;
        return ret;
    }

    /* Writes a writable object back and waits for the end. */
    static __attribute__((noinline)) int flush(void *ptr, unsigned int dmaTag)
    {
        MemBlockHeader *r;
        const int ret = lookup(ptr, r);
        if (!ret)
            flushRecord(r, dmaTag);
        return ret;
    }

    /* Writes all writable objects back; they stay cached. */
    static __attribute__((noinline)) void flushAll(unsigned int dmaTag)
    {
        for (unsigned int i = 0; i < MAX_DIR_ENTRY; i++)
            if (MemBlockHeader *r = recordAt(i))
                flushRecord(r, dmaTag);
    }

    /* Reads all cached objects from main memory again. */
    static __attribute__((noinline)) void refreshAll(unsigned int dmaTag)
    {
        for (unsigned int i = 0; i < MAX_DIR_ENTRY; i++) {
            MemBlockHeader *r = recordAt(i);
            if (!r)
                continue;
            waitFetch(r);
            const uint32_t vtab = *word(r->ls & ~3u);
            r->tag() = static_cast<uint8_t>(dmaTag);
            if (r->external)
                fetchExact(r, dmaTag);
            else
                fetch(r);
            waitFetch(r);
            if (r->orgVtab)
                *word(r->ls) = vtab;
        }
    }

    static unsigned int getDmaTag(void *ptr)
    {
        MemBlockHeader *r;
        return lookup(ptr, r) ? DMATag::getSystemDmaTag() : r->tag();
    }

    static int isCachedPointer(void *ptr) { return findRecord(address(ptr)) != 0; }

    /* Safe mode: the Pointer instances that hold a reference. */
    static int registerReference(void *obj)
    {
#if CELL_SWCACHE_SAFE_LV >= 1
        const int at = findReference(address(obj));
        if (at >= 0)
            return CELL_SWCACHE_ERROR_MEM_LEAKED;
        const int empty = findReference(0);
        __CELL_SWCACHE_ASSERT(empty >= 0, "the reference directory is full\n");
        if (empty >= 0)
            state().refs[empty] = address(obj);
#else
        (void)obj;
#endif
        return CELL_OK;
    }

    static void unregisterReference(void *obj)
    {
#if CELL_SWCACHE_SAFE_LV >= 1
        const int at = findReference(address(obj));
        if (at >= 0)
            state().refs[at] = 0;
#else
        (void)obj;
#endif
    }

    static int existsReference(void *obj)
    {
#if CELL_SWCACHE_SAFE_LV >= 1
        return findReference(address(obj)) >= 0;
#else
        (void)obj;
        return 0;
#endif
    }

private:
    typedef uint32_t Word __attribute__((may_alias));

    static const uint32_t LS_SIZE = 0x40000;
    static const uint32_t ONE_REFERENCE = 1u << REFCOUNT_SA;

    struct State {
        Set *dir;
        uint32_t *refs;
        unsigned int cursor;    /* where the next search for a victim starts */
        unsigned int externals; /* objects of grabWithNoAlloc() */
    };

    static State &state()
    {
        static State s;
        return s;
    }

    static Set *dir() { return state().dir; }
    static uint32_t address(const void *p)
    {
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
    }
    static void *local(uint32_t ls) { return reinterpret_cast<void *>(ls); }
    static Word *word(uint32_t ls) { return reinterpret_cast<Word *>(ls); }

    static unsigned int setOf(uint32_t ea)
    {
        const uint32_t line = ea >> 4;
        return (line ^ (line >> tDirSize) ^ (line >> (2 * tDirSize))) &
               ((1u << tDirSize) - 1);
    }

    static MemBlockHeader *recordAt(unsigned int i)
    {
        const Set &s = dir()[i >> 4];
        return s.ea[i & 15]
            ? reinterpret_cast<MemBlockHeader *>(s.info[i & 15] & (LS_SIZE - 1)) : 0;
    }

    static MemBlockHeader *findEa(uint32_t ea)
    {
        const unsigned int set = setOf(ea);
        const int way = __camFind16(dir()[set].ea, ea);
        return way < 0 ? 0 : recordAt(set * 16 + way);
    }

    /* An allocated object has its record in the quadword before it.  The
     * directory says whether that is really a record. */
    static MemBlockHeader *findRecord(uint32_t ls)
    {
        if (ls < 16 || ls >= LS_SIZE || !dir())
            return 0;
        MemBlockHeader *r = reinterpret_cast<MemBlockHeader *>((ls & ~15u) - 16);
        const unsigned int i = r->index;
        if (i < MAX_DIR_ENTRY && recordAt(i) == r && r->ls == ls)
            return r;
        if (state().externals)
            for (unsigned int k = 0; k < MAX_DIR_ENTRY; k++) {
                r = recordAt(k);
                if (r && r->ls == ls)
                    return r;
            }
        return 0;
    }

    static MemBlockHeader *find(uint32_t p)
    {
        return !p ? 0 : p < LS_SIZE ? findRecord(p) : findEa(p);
    }

    static int lookup(void *ptr, MemBlockHeader *&r)
    {
        const uint32_t p = address(ptr);
        if (!p)
            return CELL_SWCACHE_ERROR_NULL_POINTER;
        if (p >= LS_SIZE)
            return CELL_SWCACHE_ERROR_INVAL;
        r = findRecord(p);
        return r ? CELL_OK : static_cast<int>(CELL_SWCACHE_ERROR_NON_CACHED_POINTER);
    }

    static void enter(MemBlockHeader *r, int index, uint32_t ea, uint32_t writable,
                      unsigned int tag)
    {
        r->index = static_cast<uint16_t>(index);
        r->ea() = ea;
        r->info() = address(r) | writable | ONE_REFERENCE;
        r->tag() = static_cast<uint8_t>(tag);
    }

    static void fetch(MemBlockHeader *r)
    {
        DMATag::__get(local(r->ls), r->ea(), r->size, r->tag());
        DMATag::__addPending(r->tag());
        r->info() |= IS_LOADING;
    }

    /* A buffer of the program: the bytes around the object are not ours, so
     * the partial lines at both ends go through a line of our own. */
    static void fetchExact(MemBlockHeader *r, unsigned int tag)
    {
        uint32_t ls = r->ls, ea = r->ea(), left = r->size;
        while (left) {
            uint32_t n;
            if ((ea & 15) || left < 16) {
                vec_uint4 line;
                n = 16 - (ea & 15);
                if (n > left)
                    n = left;
                DMATag::__get(&line, ea, n, tag);
                DMATag::__wait(1u << tag);
                memcpy(local(ls), reinterpret_cast<char *>(&line) + (ea & 15), n);
            } else {
                n = left & ~15u;
                DMATag::__get(local(ls), ea, n, tag);
                DMATag::__wait(1u << tag);
            }
            ls += n;
            ea += n;
            left -= n;
        }
    }

    static bool waitFetch(MemBlockHeader *r)
    {
        uint32_t &info = r->info();
        if (!(info & IS_LOADING))
            return false;
        DMATag::__wait(1u << r->tag());
        info &= ~static_cast<uint32_t>(IS_LOADING);
        return true;
    }

    /* A Pointer that is a member of the object and grabbed holds its local
     * storage address, which must not reach main memory. */
    static void checkMembers(const MemBlockHeader *r)
    {
#if CELL_SWCACHE_SAFE_LV >= 1
        const uint32_t *refs = state().refs;
        for (unsigned int i = 0; i < SIZE_OF_REF_DIR / 4; i++)
            __CELL_SWCACHE_ASSERT(!refs[i] || refs[i] - r->ls >= r->size,
                                  "object %#x is written while its member %#x is grabbed\n",
                                  (unsigned int)r->ea(), (unsigned int)refs[i]);
#else
        (void)r;
#endif
    }

    /* Starts the write-back of a writable object, with its PPU table. */
    static bool writeBack(MemBlockHeader *r, unsigned int tag)
    {
        if (!(r->info() & IS_WRITABLE))
            return false;
        waitFetch(r);
        if (r->orgVtab)
            *word(r->ls) = r->orgVtab;
        __CELL_SWCACHE_DPRINTF("write %#x from %#x, size %u, tag %u\n",
                               (unsigned int)r->ea(), (unsigned int)r->ls,
                               (unsigned int)r->size, tag);
        checkMembers(r);
        DMATag::__put(local(r->ls), r->ea(), r->size, tag);
        return true;
    }

    static void flushRecord(MemBlockHeader *r, unsigned int tag)
    {
        const uint32_t vtab = r->orgVtab ? *word(r->ls) : 0;
        if (!writeBack(r, tag))
            return;
        DMATag::__wait(1u << tag);
        if (r->orgVtab)
            *word(r->ls) = vtab;
    }

    /* Forgets an object. */
    static void drop(MemBlockHeader *r)
    {
        state().externals -= r->external;
        r->ea() = 0;
        r->info() = 0;
        r->index = 0xffff;
        tHeap::free(r);
    }

    /* Writes an unused object back, waits, and frees its space. */
    static int evict(MemBlockHeader *r)
    {
        const unsigned int tag = r->tag();
        int states = 0;
        waitFetch(r);
        if (writeBack(r, tag)) {
            DMATag::__wait(1u << tag);
            states = WRITEBACK_KICKED;
        }
        drop(r);
        return states;
    }

    /* Frees the next unused object of the entries; -1 when all are in use. */
    static __attribute__((noinline)) int evictOne(unsigned int begin, unsigned int count)
    {
        State &s = state();
        for (unsigned int n = 0; n < count; n++) {
            const unsigned int i = begin + (s.cursor++ & (count - 1));
            MemBlockHeader *r = recordAt(i);
            if (r && !(r->info() >> REFCOUNT_SA))
                return evict(r);
        }
        return -1;
    }

    static int newEntry(uint32_t ea, int &states)
    {
        const unsigned int set = setOf(ea);
        int way = __camFind16(dir()[set].ea, 0);
        if (way < 0) {
            const int kicked = evictOne(set * 16, 16);
            if (kicked < 0)
                return -1;
            states |= kicked;
            way = __camFind16(dir()[set].ea, 0);
        }
        return static_cast<int>(set * 16) + way;
    }

    /* One more reference to a cached object.  0: it is too short for the
     * request and unused, so it can be read again. */
    static int hit(MemBlockHeader *r, size_t size, unsigned int needWriteBack,
                   unsigned int hasVtable)
    {
        uint32_t orgVtab = 0;
        Vtab *vtab = 0;
        if (hasVtable && !r->orgVtab) {
            uint32_t classSize;
            waitFetch(r);
            orgVtab = *word(r->ls);
            vtab = ClassIdTabHeader::__find(orgVtab, classSize);
            if (!vtab)
                return CELL_SWCACHE_ERROR_VTAB;
            if (size < classSize)
                size = classSize;
        }
        uint32_t &info = r->info();
        if (r->size < size) {
            if (!(info >> REFCOUNT_SA))
                return 0;
            /* In use: it can neither grow nor move, and existing programs
             * expect the short object here, not an error.  The bytes behind
             * r->size are not the caller's: they are never written back. */
#ifdef CELL_SWCACHE_SIZE_CHECK
            __CELL_SWCACHE_ASSERT(0, "object %#x is in use with %u bytes, %u are needed\n",
                                  (unsigned int)r->ea(), (unsigned int)r->size,
                                  (unsigned int)size);
#endif
        }
        if (vtab) {
            r->orgVtab = orgVtab;
            *word(r->ls) = address(vtab);
        }
        info = (info + ONE_REFERENCE) | (needWriteBack & IS_WRITABLE);
        return static_cast<int>(CACHED | (info & (IS_LOADING | IS_WRITABLE)));
    }

#if CELL_SWCACHE_SAFE_LV >= 1
    static int findReference(uint32_t obj)
    {
        const uint32_t *refs = state().refs;
        for (unsigned int i = 0; i < SIZE_OF_REF_DIR / 4; i += 16) {
            const int at = __camFind16(refs + i, obj);
            if (at >= 0)
                return static_cast<int>(i) + at;
        }
        return -1;
    }
#endif
};

} /* namespace swcache */
} /* namespace cell */
#endif

#endif /* __PS3DK_CELL_SWCACHE_DEFAULT_CACHE_H__ */
