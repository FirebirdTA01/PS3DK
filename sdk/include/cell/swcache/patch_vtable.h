/* cell/swcache/patch_vtable.h - virtual functions of PPU objects on the SPU.
 *
 * An object that the PPU made starts with the address of a PPU table of
 * virtual functions.  The class ID table (made on the PPU, copied to the SPU)
 * turns that address into a number; the program's own callback turns the number
 * into a table with SPU functions.  buildVtable() makes such a table with only
 * the functions that the program names.
 */
#ifndef __PS3DK_CELL_SWCACHE_PATCH_VTABLE_H__
#define __PS3DK_CELL_SWCACHE_PATCH_VTABLE_H__

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <cell/swcache/define.h>
#include <cell/swcache/types.h>

/* Compile with -Wno-pmf-conversions. */
#define CELL_SWCACHE_VFUNC(x) (void *)&x, &x

#ifdef __cplusplus
namespace cell {
namespace swcache {

typedef uintptr_t Vtab;

class ClassIdTabHeader {
public:
    typedef struct Vtab2id {
        uint32_t vtab;          /* PPU address, as an object holds it */
        uint16_t id;
        uint16_t reserved;
    } Vtab2id;

    typedef Vtab *(*FpBuildVtable)(uint16_t id, Vtab *pVtab);

    enum { MAX_SIZ_VTAB = 4 * 1024 };

    ClassIdTabHeader()
    {
        mCount = 0;
        mReserved[0] = mReserved[1] = mReserved[2] = 0;
    }

    /* Bytes that the SPU has to read: the header and the used entries. */
    unsigned int getSize()
    {
        return sizeof(ClassIdTabHeader) + mCount * sizeof(Vtab2id);
    }

#ifdef __SPU__
    static void setClassIdTabOnSPU(ClassIdTabHeader *pTab) { state().tab = pTab; }
    static void setFpBuildVtable(FpBuildVtable fp) { state().build = fp; }

    /* The variable arguments are CELL_SWCACHE_VFUNC() pairs and a final 0. */
    static __attribute__((noinline)) Vtab *buildVtable(uint16_t id, Vtab *pOrgVtab,
                                                       uint16_t size_of_class, ...)
    {
        (void)pOrgVtab;
        for (Table *t = state().tables; t; t = t->next)
            if (t->id == id)
                return t->slots;

        typedef void (ClassIdTabHeader::*AnyMethod)();
        union Method {
            AnyMethod method;
            struct { uint32_t word; int32_t adjust; } raw;
        };
        /* A virtual function is "offset in the table + 1" in the first word. */
        va_list ap;
        unsigned int slots = 0;
        va_start(ap, size_of_class);
        while (va_arg(ap, void *)) {
            Method m;
            m.method = va_arg(ap, AnyMethod);
            if ((m.raw.word & 1) && m.raw.word / sizeof(Vtab) + 1 > slots)
                slots = m.raw.word / sizeof(Vtab) + 1;
        }
        va_end(ap);
        if (slots * sizeof(Vtab) > MAX_SIZ_VTAB)
            return 0;

        Table *t = static_cast<Table *>(
            ::malloc(sizeof(Table) + slots * sizeof(Vtab)));
        if (!t)
            return 0;
        t->id = id;
        t->size = size_of_class;
        t->before[0] = t->before[1] = 0;
        for (unsigned int i = 0; i < slots; i++)
            t->slots[i] = reinterpret_cast<Vtab>(&notRegistered);
        va_start(ap, size_of_class);
        while (void *func = va_arg(ap, void *)) {
            Method m;
            m.method = va_arg(ap, AnyMethod);
            if (m.raw.word & 1)
                t->slots[m.raw.word / sizeof(Vtab)] = reinterpret_cast<Vtab>(func);
        }
        va_end(ap);
        t->next = state().tables;
        state().tables = t;
        return t->slots;
    }

    /* SPU table for a PPU table address, and the size of the class (0 when the
     * callback returned a table that buildVtable() did not make). */
    static __attribute__((noinline)) Vtab *__find(uint32_t ppuVtab, uint32_t &size)
    {
        State &s = state();
        size = 0;
        if (!s.tab || !s.build)
            return 0;
        const Vtab2id *e = s.tab->entries();
        for (unsigned int i = 0; i < s.tab->mCount; i++) {
            if (e[i].vtab != ppuVtab)
                continue;
            Vtab *v = s.build(e[i].id, reinterpret_cast<Vtab *>(ppuVtab));
            for (const Table *t = s.tables; t; t = t->next)
                if (t->slots == v)
                    size = t->size;
            return v;
        }
        return 0;
    }
#endif

protected:
    /* pVtab is the symbol _ZTV<class>; an object points behind its first two
     * words. */
    void insertVtab(char pVtab[], uint16_t id)
    {
        Vtab2id *e = entries() + mCount++;
        e->vtab = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(pVtab) + 2 * sizeof(void *));
        e->id = id;
        e->reserved = 0;
    }

private:
    uint32_t mCount;
    uint32_t mReserved[3];

    /* The array that the derived class declares right behind this header. */
    Vtab2id *entries()
    {
        uintptr_t p = reinterpret_cast<uintptr_t>(this) + sizeof(ClassIdTabHeader);
        __asm__("" : "+r"(p));
        return reinterpret_cast<Vtab2id *>(p);
    }

#ifdef __SPU__
    struct Table {
        Table *next;
        uint16_t id;
        uint16_t size;
        Vtab before[2];         /* offset to top and type information */
        Vtab slots[1];
    };

    struct State {
        ClassIdTabHeader *tab;
        FpBuildVtable build;
        Table *tables;
    };

    static State &state()
    {
        static State s;
        return s;
    }

    /* Called for a virtual function that buildVtable() was not given. */
    static void notRegistered()
    {
        __CELL_SWCACHE_ASSERT(0, "virtual function without CELL_SWCACHE_VFUNC\n");
    }
#endif
} __attribute__((aligned(16)));   /* the SPU reads the table by DMA */

} /* namespace swcache */
} /* namespace cell */
#endif /* __cplusplus */

#endif /* __PS3DK_CELL_SWCACHE_PATCH_VTABLE_H__ */
