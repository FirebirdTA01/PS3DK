// Every class and operator of <cell/swcache.h>, for both processors.
// Compiled only (spu-software-cache-test.sh); the sample
// samples/spu/software-cache runs the classes.
#include <cell/swcache.h>

using namespace cell::swcache;

struct Item {
    int value;
    Pointer<Item> next;
};
typedef Pointer<Item> Reader;
typedef Pointer<Item, RW_MODE> Writer;

template class cell::swcache::Pointer<Item>;
template class cell::swcache::Pointer<Item, RW_MODE>;
template class cell::swcache::Variable<Item>;
template class cell::swcache::Variable<Item, RW_MODE>;
#ifdef __SPU__
template class cell::swcache::PatchObject<Item>;
template class cell::swcache::PatchObject<Item, RW_MODE, HAS_VTABLE>;
template class cell::swcache::DefaultCache<>;
#endif

// The layout is part of the interface: both processors read it.
typedef char pointerIsEightBytes[sizeof(Reader) == 8 ? 1 : -1];
typedef char itemHasNoGap[sizeof(Item) == 12 ? 1 : -1];

int compare(Reader a, Writer b, Item *raw);
int compare(Reader a, Writer b, Item *raw)
{
    return (a == b) + (a != b) + (a < b) + (a >= a) + (a == raw) + (raw == a) + (raw != b) +
           (a == 0) + (a != 0) + (a == NULL) + (b != NULL) + (a > raw) + !a + (a && b) +
           (a ? 1 : 0);
}

void step(Reader a, Item *raw);
void step(Reader a, Item *raw)
{
    Reader b;
    b = raw;
    b = a;
    b++;
    ++b;
    b--;
    --b;
    b += 2;
    b -= 1;
    a = b + 1;
    a = b - 1;
    void *address = a;
    (void)address;
    if (a)
        b = 0;
}
