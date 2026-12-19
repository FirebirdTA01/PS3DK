# SPU software cache: `<cell/swcache.h>`

SPU code can only work on data in local store. `<cell/swcache.h>` lets it use a
data structure in main memory through pointers: the classes fetch an object when
it is used, keep it in a cache in local store, and write it back. It is C++ and
headers only; there is no library to link.

```cpp
#include <cell/swcache.h>
using namespace cell::swcache;

static uint8_t heap[16 * 1024] __attribute__((aligned(128)));

struct Node { int value; Pointer<Node> next; };   // same layout on the PPU

void addOne(Node *list)                           // a main memory address
{
    CacheResource<DefaultCache<> >::initialize(heap, sizeof(heap));
    Pointer<Node, RW_MODE> node(list);
    while (node) {
        node->value++;
        Pointer<Node, RW_MODE> next = node->next;
        if (!next)
            break;
        node = next;
    }
    node = 0;
    CacheResource<DefaultCache<> >::finalize();   // writes everything back
}
```

## When to use it

Turn to it when the data has pointers in it (lists, trees, objects with virtual
functions), when one object is used many times, or when code written for the PPU
has to run on an SPU with few changes.

Leave it out when the job knows its data beforehand. A plain DMA list with two
buffers moves an array with far less work: every first use of an object here
costs one blocking transfer, and every use of a `Pointer` costs a look-up.

## The classes

| Class | Use |
|---|---|
| `Pointer<T, mode>` | a smart pointer; may also be a member of a structure in main memory (8 bytes on both sides) |
| `PatchObject<T, mode>` and the `CELL_SWCACHE_PATCH_…` macros | turn an ordinary pointer variable into a local one for the rest of a block |
| `Variable<T, mode>` | one copy of an object on the stack, without the cache |
| `DefaultCache<Heap>` | the cache: `grab`, `release`, `grabIfCached`, `flush`, `flushAll`, `refreshAll` |
| `DefaultHeap` | the memory it uses |
| `ClassIdTabHeader` | the table that lets an SPU call virtual functions of objects that the PPU made |

The mode is `RO_MODE` (default) or `RW_MODE`. **Only an object that was taken
with `RW_MODE` is written back.** Changes to an object taken with `RO_MODE` are
lost without a message.

## Rules

- A `Pointer` that is made from an address or from another `Pointer` fetches its
  object at once. One without an initial value fetches at its first use. Both
  release the object at the end of their block.
- A `Pointer` inside an object of the cache only holds the address. Assign to it
  to change a link. Copy it to another `Pointer`, or put a `Pointer<T>::Grab` on
  it for a block, before you use the object behind it.
- With the `CELL_SWCACHE_PATCH_…` macros, store only main memory addresses in an
  object. A local address becomes a main memory address again when the field is
  patched for a block: `T *&field = object->next;
  CELL_SWCACHE_PATCH_CONST_OBJECT(T, field);`
- The heap must be aligned to 16 bytes. `DefaultCache<>::SIZE_OF_DIR` bytes of
  it hold the directory. Each object needs its size, rounded up to 16 bytes at
  both ends, and 32 bytes for the cache and the heap. An object in use cannot
  leave the heap, so the heap must hold everything that is in use at one time;
  otherwise `grab` returns `CELL_SWCACHE_ERROR_NOMEM`.
- Exactly the bytes of an object are written, so a neighbour in main memory may
  be changed by somebody else at the same time. The object itself may not: the
  cache is not coherent with other processors. Use `flushAll` and `refreshAll`
  at the points where data changes hands.
- Two objects that overlap in main memory must not both be in the cache for
  writing, with one exception: a larger request for the same address.
- The cache uses DMA tags 0 to 31. `DMATag::reserveChannels(mask)` keeps tags
  for the program.
- An SPU thread or job has to call `finalize` before it ends. Objects still in
  the cache are not written by themselves.

## Object sizes

The first request decides how many bytes of an object are in the cache. A
larger request for the same address reads the object anew, but only while nobody
uses it. While it is in use, `grab` returns `CACHED` and the short object: the
bytes behind the first size are not part of it, and **writes to them are lost**.
Grab an object with its full size the first time, also when the first user
needs only its first members. `CELL_SWCACHE_SIZE_CHECK` finds such places.

## Pointers inside objects

A `Pointer` that is a member of a cached object keeps its local storage address
in the object while it is grabbed. **Release it before the object is written
back** (`flush`, `flushAll`, `finalize`, or the release of the object itself):
otherwise this state reaches main memory, and the next SPU that loads the object
takes the member for a grabbed one. `CELL_SWCACHE_SAFE_LV=1` finds such places.

## Virtual functions

The first word of an object that the PPU made is the address of a PPU table.
With `HAS_VTABLE` (or `CELL_SWCACHE_PATCH_VCLASS`) the cache puts an SPU table
in its place and restores the PPU address before the object is written back. The
program supplies two things: a `ClassIdTabHeader` table on the PPU that gives
each class a number, and a function on the SPU that builds the table for a
number with `buildVtable`. Compile that file with `-Wno-pmf-conversions`
(`CELL_SWCACHE_VFUNC` takes the address of a member function) and without
`-fpic`. This works with 32-bit PPU programs only: a `-mlp64` object has a
64-bit table address, which has no counterpart on the SPU.

## Checks while developing

| Define | Effect |
|---|---|
| `CELL_SWCACHE_DEBUG` | prints a line for each cache operation (needs `spu_printf`) |
| `CELL_SWCACHE_ASSERT_VERBOSE` | prints the reason before a check stops the SPU |
| `CELL_SWCACHE_SAFE_LV=1` | also checks that each `Pointer` releases only what it grabbed, and that no member is grabbed when an object is written |
| `CELL_SWCACHE_SIZE_CHECK` | stops when an object in use is smaller than the request (see [Object sizes](#object-sizes)) |

They cost local store and time; leave them off in a release build.

The sample [`samples/spu/software-cache`](../samples/spu/software-cache) uses
every class and checks the bytes in main memory afterwards.
