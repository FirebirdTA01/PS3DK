/* cell/spurs/types.h - SPURS opaque types + C++ class wrappers.
 *
 * Independent surface matching the platform ABI's cell/spurs/types.h
 * ABI for the C-level CellSpursAttribute / CellSpurs / CellSpurs2
 * byte-array containers, plus the `cell::Spurs::*` C++ class
 * wrappers that existing PS3 samples use.  The C++ classes inherit
 * the byte-array types and add inline methods that forward to the C
 * entry points exported by libspurs_stub.a.  Zero additional data
 * members - the byte-array size is authoritative.
 */
#ifndef __PS3DK_CELL_SPURS_TYPES_H__
#define __PS3DK_CELL_SPURS_TYPES_H__

#include <stdint.h>
#include <stdbool.h>

#ifndef __SPU__
#include <sys/types.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <ppu-types.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_SPURS_MAX_SPU                 8
#define CELL_SPURS_NAME_MAX_LENGTH         15

#define CELL_SPURS_MAX_WORKLOAD            16
#define CELL_SPURS_MAX_WORKLOAD1           16
#define CELL_SPURS_MAX_WORKLOAD2           32
#define CELL_SPURS_MAX_PRIORITY            16

#define CELL_SPURS_ATTRIBUTE_ALIGN         8
#define CELL_SPURS_ATTRIBUTE_SIZE          512
#define CELL_SPURS_ALIGN                   128
#define CELL_SPURS_SIZE                    4096
#define CELL_SPURS_SIZE2                   8192

/* Fixed SPU local-storage addresses the SPURS kernel reserves in every
 * SPU it runs on, and the MFC tag the kernel keeps for its own DMA. */
#define CELL_SPURS_INTERRUPT_VECTOR        0x000
#define CELL_SPURS_LOCK_LINE               0x080
#define CELL_SPURS_KERNEL_CONTEXT          0x100
#define CELL_SPURS_KERNEL_DMA_TAG_ID       31

typedef unsigned CellSpursWorkloadId;
typedef unsigned CellSpursTaskId;

/* Forward declaration only - the full CellSpursTaskset definition
 * lives in cell/spurs/task_types.h which we haven't ported yet.
 * Sub-primitives (barrier, event_flag, queue, semaphore) take
 * CellSpursTaskset* in their taskset-variant initializers; samples
 * can reach them via the IWL (in-workload) variants that take
 * CellSpurs* instead until task_types.h lands. */
struct CellSpursTaskset;
typedef struct CellSpursTaskset CellSpursTaskset;

struct CellSpursSystemWorkloadAttribute;
typedef struct CellSpursSystemWorkloadAttribute CellSpursSystemWorkloadAttribute;

typedef struct CellSpursAttribute {
    unsigned char skip[CELL_SPURS_ATTRIBUTE_SIZE];
} __attribute__((aligned(CELL_SPURS_ATTRIBUTE_ALIGN))) CellSpursAttribute;

typedef struct CellSpurs {
    unsigned char skip[CELL_SPURS_SIZE];
} __attribute__((aligned(CELL_SPURS_ALIGN))) CellSpurs;

/* Forward-declare CellSpurs2 for the C prototype at line ~118.  In C
 * the typedef below provides the concrete type; in C++ the typedef is
 * guarded out and the forward-decl ensures the name is visible before
 * the full struct CellSpurs2 definition later in this file. */
struct CellSpurs2;

/* CellSpurs2 has the same alignment as CellSpurs and is twice the
 * byte-array size.  In C++ it's derived from cell::Spurs::Spurs to
 * allow polymorphic passing to functions that take a CellSpurs* - the
 * extra bytes lie immediately after the inherited 4096-byte region.
 * The C-only branch is a flat 8192-byte container. */
#ifndef __cplusplus
typedef struct CellSpurs2 {
    unsigned char skip[CELL_SPURS_SIZE2];
} __attribute__((aligned(CELL_SPURS_ALIGN))) CellSpurs2;
#endif

/* C entry points consumed by the C++ wrappers + direct-C callers.
 * All resolve to NIDs in libspurs_stub.a.  PPU-side only - SPU code
 * sees a CellSpurs* purely as an opaque EA target. */

#define _CELL_SPURS_ATTRIBUTE_REVISION     0x02
#define _CELL_SPURS_INTERNAL_VERSION       0x330000

#ifdef __cplusplus
}   /* extern "C" -- closed before PPU-only region so SPU compilation pairs */
#endif

#ifndef __SPU__

#ifdef __cplusplus
extern "C" {
#endif

extern int _cellSpursAttributeInitialize(CellSpursAttribute *attr,
                                         unsigned int revision,
                                         unsigned int sdkVersion,
                                         unsigned int nSpus,
                                         int spuPriority,
                                         int ppuPriority,
                                         bool exitIfNoWork);
extern int cellSpursAttributeSetNamePrefix(CellSpursAttribute *attr,
                                           const char *name,
                                           size_t size);
extern int cellSpursAttributeSetMemoryContainerForSpuThread(
                                           CellSpursAttribute *attr,
                                           sys_memory_container_t container);
extern int cellSpursAttributeSetSpuThreadGroupType(CellSpursAttribute *attr,
                                                   int type);
extern int cellSpursAttributeEnableSpuPrintfIfAvailable(CellSpursAttribute *attr);
extern int cellSpursAttributeEnableSystemWorkload(CellSpursAttribute *attr,
                                                  const uint8_t priority[8],
                                                  unsigned int maxSpu,
                                                  const bool isPreemptible[8]);

extern int cellSpursInitialize(CellSpurs *spurs,
                               unsigned int nSpus,
                               int spuPriority,
                               int ppuPriority,
                               bool exitIfNoWork);
extern int cellSpursInitializeWithAttribute(CellSpurs *spurs,
                                            const CellSpursAttribute *attr);
extern int cellSpursInitializeWithAttribute2(CellSpurs2 *spurs,
                                             const CellSpursAttribute *attr);
extern int cellSpursFinalize(CellSpurs *spurs);
extern int cellSpursWakeUp(CellSpurs *spurs);
extern int cellSpursGetNumSpuThread(CellSpurs *spurs, unsigned int *nThreads);
extern int cellSpursGetSpuThreadId(CellSpurs *spurs,
                                   sys_spu_thread_t *threads,
                                   unsigned int *nThreads);
extern int cellSpursGetSpuThreadGroupId(CellSpurs *spurs,
                                        sys_spu_group_t *groupId);

/* Workload control from the PPU: priorities are per SPU (0 = highest,
 * 0x0f = lowest, 0 on an SPU = never runs there). */
extern int cellSpursSetMaxContention(CellSpurs *spurs, CellSpursWorkloadId id,
                                     unsigned int maxContention);
extern int cellSpursSetPriorities(CellSpurs *spurs, CellSpursWorkloadId id,
                                  const uint8_t priorities[CELL_SPURS_MAX_SPU]);
extern int cellSpursSetPriority(CellSpurs *spurs, CellSpursWorkloadId id,
                                unsigned int spuId, unsigned int priority);
extern int cellSpursSetPreemptionVictimHints(CellSpurs *spurs,
                                             const bool isPreemptible[CELL_SPURS_MAX_SPU]);

/* Filled by cellSpursGetInfo; 280 bytes. */
typedef struct CellSpursInfo {
    int nSpus;
    int spuThreadGroupPriority;
    int ppuThreadPriority;
    bool exitIfNoWork;
    bool spurs2;
    uint8_t __padding24[2];
    void *traceBuffer ATTRIBUTE_PRXPTR;  /* 32-bit as the SPURS module writes it */
    uint32_t __padding32;
    uint64_t traceBufferSize;
    uint32_t traceMode;
    sys_spu_thread_group_t spuThreadGroup;
    sys_spu_thread_t spuThreads[CELL_SPURS_MAX_SPU];
    __extension__ union {                   /* both spellings are in use */
        sys_ppu_thread_t spursHandlerThread0;
        sys_ppu_thread_t spursHandelerThread0;
    };
    __extension__ union {
        sys_ppu_thread_t spursHandlerThread1;
        sys_ppu_thread_t spursHandelerThread1;
    };
    char namePrefix[CELL_SPURS_NAME_MAX_LENGTH + 1];
    uint32_t namePrefixLength;           /* 32-bit in both PPU data models */
    uint32_t deadlineMissCounter;
    uint32_t deadlineMeetCounter;
    uint8_t padding[280 - 3 * sizeof(int) - 2 * sizeof(bool) - 2
                    - 4 - 4 - 8 - 4                  /* traceBuffer, __padding32, traceBufferSize, traceMode */
                    - sizeof(sys_spu_thread_group_t)
                    - CELL_SPURS_MAX_SPU * sizeof(sys_spu_thread_t)
                    - 2 * sizeof(sys_ppu_thread_t)
                    - (CELL_SPURS_NAME_MAX_LENGTH + 1)
                    - 4 - 2 * 4];                    /* namePrefixLength, the two counters */
} CellSpursInfo;

extern int cellSpursGetInfo(CellSpurs *spurs, CellSpursInfo *info);

static inline int cellSpursAttributeInitialize(CellSpursAttribute *attr,
                                               unsigned int nSpus,
                                               int spuPriority,
                                               int ppuPriority,
                                               bool exitIfNoWork)
{
    return _cellSpursAttributeInitialize(attr,
                                         _CELL_SPURS_ATTRIBUTE_REVISION,
                                         _CELL_SPURS_INTERNAL_VERSION,
                                         nSpus, spuPriority, ppuPriority,
                                         exitIfNoWork);
}

#ifdef __cplusplus
}   /* extern "C" */

/* C++ class wrappers - inline forwarders over the C entry points.  No
 * extra data members; these are pure methods living on top of the
 * inherited byte-array container. */

#include <cell/spurs/exception.h>   /* the Spurs exception-handler members */
#include <cell/spurs/lv2_event_queue.h>   /* Spurs::attach/detachLv2EventQueue */

namespace cell {
namespace Spurs {

class SpursAttribute : public CellSpursAttribute {
public:
    static int initialize(SpursAttribute *attribute,
                          unsigned int nSpus,
                          int spuPriority,
                          int ppuPriority,
                          bool exitIfNoWork)
    {
        return cellSpursAttributeInitialize(attribute, nSpus,
                                            spuPriority, ppuPriority,
                                            exitIfNoWork);
    }

    int setNamePrefix(const char *name, size_t size)
    { return cellSpursAttributeSetNamePrefix(this, name, size); }

    int setMemoryContainerForSpuThread(sys_memory_container_t container)
    { return cellSpursAttributeSetMemoryContainerForSpuThread(this, container); }

    int setSpuThreadGroupType(int type)
    { return cellSpursAttributeSetSpuThreadGroupType(this, type); }

    int enableSpuPrintfIfAvailable()
    { return cellSpursAttributeEnableSpuPrintfIfAvailable(this); }

    int enableSystemWorkload(const uint8_t priority[8],
                             unsigned int maxSpu,
                             const bool isPreemptible[8])
    { return cellSpursAttributeEnableSystemWorkload(this, priority, maxSpu, isPreemptible); }
};

class Spurs : public CellSpurs {
public:
    static const uint32_t kMaxWorkload = CELL_SPURS_MAX_WORKLOAD;
    static const uint32_t kMaxPriority = CELL_SPURS_MAX_PRIORITY;
    static const uint32_t kAlign       = CELL_SPURS_ALIGN;
    static const uint32_t kSize        = CELL_SPURS_SIZE;

    static int initialize(Spurs *spurs,
                          unsigned int nSpus,
                          int spuPriority,
                          int ppuPriority,
                          bool exitIfNoWork)
    { return cellSpursInitialize(spurs, nSpus, spuPriority, ppuPriority, exitIfNoWork); }

    static int initialize(Spurs *spurs, const CellSpursAttribute *attr)
    { return cellSpursInitializeWithAttribute(spurs, attr); }

    static int initializeWithAttribute(Spurs *spurs, const CellSpursAttribute *attr)
    { return cellSpursInitializeWithAttribute(spurs, attr); }

    int finalize()
    { return cellSpursFinalize(this); }

    int wakeUp()
    { return cellSpursWakeUp(this); }

    int enableExceptionEventHandler(bool flag)
    { return cellSpursEnableExceptionEventHandler(this, flag); }

    int setExceptionEventHandler(CellSpursWorkloadId id, CellSpursExceptionEventHandler eaHandler, void *arg)
    { return cellSpursSetExceptionEventHandler(this, id, eaHandler, arg); }

    int unsetExceptionEventHandler(CellSpursWorkloadId id)
    { return cellSpursUnsetExceptionEventHandler(this, id); }

    int setGlobalExceptionEventHandler(CellSpursGlobalExceptionEventHandler eaHandler, void *arg)
    { return cellSpursSetGlobalExceptionEventHandler(this, eaHandler, arg); }

    int unsetGlobalExceptionEventHandler()
    { return cellSpursUnsetGlobalExceptionEventHandler(this); }

    int getNumSpuThread(unsigned int *nThreads)
    { return cellSpursGetNumSpuThread(this, nThreads); }

    int getSpuThreadId(sys_spu_thread_t *threads, unsigned int *nThreads)
    { return cellSpursGetSpuThreadId(this, threads, nThreads); }

    int getSpuThreadGroupId(sys_spu_group_t *groupId)
    { return cellSpursGetSpuThreadGroupId(this, groupId); }

    int setMaxContention(CellSpursWorkloadId id, unsigned int maxContention)
    { return cellSpursSetMaxContention(this, id, maxContention); }

    int setPriorities(CellSpursWorkloadId id, const uint8_t priorities[CELL_SPURS_MAX_SPU])
    { return cellSpursSetPriorities(this, id, priorities); }

    int setPriority(CellSpursWorkloadId id, unsigned int spuId, unsigned int priority)
    { return cellSpursSetPriority(this, id, spuId, priority); }

    int setPreemptionVictimHints(const bool isPreemptible[CELL_SPURS_MAX_SPU])
    { return cellSpursSetPreemptionVictimHints(this, isPreemptible); }

    int getInfo(CellSpursInfo *info)
    { return cellSpursGetInfo(this, info); }

    int attachLv2EventQueue(sys_event_queue_t queue, uint8_t *port, int isDynamic)
    { return cellSpursAttachLv2EventQueue(this, queue, port, isDynamic); }

    int detachLv2EventQueue(uint8_t port)
    { return cellSpursDetachLv2EventQueue(this, port); }
};

}   /* namespace Spurs */
}   /* namespace cell */

/* CellSpurs2 lives outside namespace cell::Spurs in the system
 * SDK; it's a plain struct that extends cell::Spurs::Spurs with extra
 * bytes so cellSpursInitializeWithAttribute2 can fill a larger region
 * while the base CellSpurs view still works. */
struct CellSpurs2 : public cell::Spurs::Spurs {
    unsigned char skip[CELL_SPURS_SIZE2 - CELL_SPURS_SIZE];
} __attribute__((aligned(CELL_SPURS_ALIGN)));

namespace cell {
namespace Spurs {

class Spurs2 : public ::CellSpurs2 {
public:
    static const uint32_t kMaxWorkload = CELL_SPURS_MAX_WORKLOAD2;
    static const uint32_t kSize        = CELL_SPURS_SIZE2;

    static int initialize(Spurs2 *spurs2, const CellSpursAttribute *attr)
    { return cellSpursInitializeWithAttribute2(spurs2, attr); }

    static int initializeWithAttribute2(Spurs2 *spurs2, const CellSpursAttribute *attr)
    { return cellSpursInitializeWithAttribute2(spurs2, attr); }
};

}   /* namespace Spurs */
}   /* namespace cell */

#endif /* __cplusplus */

#elif defined(__cplusplus)

/* On the SPU the classes are types only: pointers to the PPU's objects and
 * their sizes.  Their functions call the PPU library. */
namespace cell {
namespace Spurs {

class SpursAttribute : public CellSpursAttribute {
};

class Spurs : public CellSpurs {
public:
    static const uint32_t kMaxWorkload = CELL_SPURS_MAX_WORKLOAD;
    static const uint32_t kMaxPriority = CELL_SPURS_MAX_PRIORITY;
    static const uint32_t kAlign       = CELL_SPURS_ALIGN;
    static const uint32_t kSize        = CELL_SPURS_SIZE;
};

}   /* namespace Spurs */
}   /* namespace cell */

struct CellSpurs2 : public cell::Spurs::Spurs {
    unsigned char skip[CELL_SPURS_SIZE2 - CELL_SPURS_SIZE];
} __attribute__((aligned(CELL_SPURS_ALIGN)));

namespace cell {
namespace Spurs {

class Spurs2 : public ::CellSpurs2 {
public:
    static const uint32_t kMaxWorkload = CELL_SPURS_MAX_WORKLOAD2;
    static const uint32_t kSize        = CELL_SPURS_SIZE2;
};

}   /* namespace Spurs */
}   /* namespace cell */

#endif /* __SPU__ */

#endif /* __PS3DK_CELL_SPURS_TYPES_H__ */
