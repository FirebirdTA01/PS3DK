/* The SPURS task behind a queue.  EDGE_DEFLATE selects the deflate task.

   While it waits for work it keeps only the last 2 KB of local store.  So
   nothing outside the stack may hold a value across the wait: the tables and
   buffers are filled anew for every element.  */
#include <cell/spurs/task.h>
#include <cell/spurs/lfqueue.h>
#include <cell/spurs/event_flag.h>
#include "family.h"
#include "dma.h"
#include "element.h"

#define TAG 1u
#define FAILED 0x80000000u

#ifdef EDGE_DEFLATE
typedef T(DeflateQueueElement) element;
enum { IN_SIZE = K(DeflateInputBufferMaxSize), OUT_SIZE = K(DeflateOutputBufferMaxSize),
       PROCESSING = K(DeflateTask_ProcessingMask) };
#else
typedef T(InflateQueueElement) element;
enum { IN_SIZE = INFLATE_INPUT_MAX, OUT_SIZE = K(InflateOutputBufferMaxSize),
       PROCESSING = K(InflateTask_ProcessingMask) };
#endif

static uint8_t input[IN_SIZE + 16] __attribute__((aligned(128)));
static uint8_t output[OUT_SIZE + 16] __attribute__((aligned(128)));

/* One segment less to do.  Returns how many are left.  */
static __attribute__((noinline)) uint32_t count_down(uint32_t ea, uint32_t failed)
{
    uint32_t line[32] __attribute__((aligned(128)));
    const uint32_t at = (ea & 127) >> 2;
    uint32_t value;

    do {
        mfc_getllar(line, ea & ~127u, 0, 0);
        mfc_read_atomic_status();
        value = line[at];
        value = (value & FAILED) | ((value - 1) & ~FAILED) | failed;
        line[at] = value;
        spu_dsync();
        mfc_putllc(line, ea & ~127u, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
    return value & ~FAILED;
}

#ifdef EDGE_DEFLATE
static __attribute__((noinline)) int work(const element *e)
{
    return FETCH_DEFLATE(e->m_eaOutputCompressedData, e->m_maxCompressedOutputSize,
        e->m_eaOutputCompressedSize, e->m_eaInputUncompressedData, e->m_uncompressedSize, TAG,
        input, sizeof input, output, sizeof output, ELEMENT_LEVEL(e)
        (T(DeflateTaskProcessing))(e->m_eaWorkToDoCounter & PROCESSING));
}
#else
/* Copy SIZE bytes; the source may lie above an overlapping target.  */
static int copy(uint32_t to, uint32_t from, uint32_t size)
{
    while (size) {
        uint32_t now = size < IN_SIZE ? size : IN_SIZE;
        PUT_UNALIGNED(ez_fetch(input, sizeof input, from, now, TAG), to, now, TAG);
        to += now;
        from += now;
        size -= now;
    }
    return 0;
}

static __attribute__((noinline)) int work(const element *e)
{
    const uint32_t begin = e->m_outputUncompSkipBeginSize, size = e->m_outputUncompPartialBuffSize;
    const uint32_t whole = begin + size + e->m_outputUncompSkipEndSize;
    const uint8_t *in;
    uint8_t *out;

    if ((e->m_eaWorkToDoCounter & PROCESSING) == K(InflateTask_Memcpy))
        return whole != e->m_compressedSize ? -1 : copy(e->m_eaUncompressed, e->m_eaCompressed + begin, size);
    if (whole < size || whole > OUT_SIZE)
        return -1;
    in = ez_fetch(input, sizeof input, e->m_eaCompressed, e->m_compressedSize, TAG);
    /* The part that is written gets the alignment of its address.  */
    out = output + ((e->m_eaUncompressed - begin) & 15);
    if (!in || Q(InflateRawData)(out, whole, ELEMENT_PROPERTIES(e) in, e->m_compressedSize))
        return -1;
    PUT_UNALIGNED(out + begin, e->m_eaUncompressed, size, TAG);
    return 0;
}
#endif

int cellSpursTaskMain(qword argTask, uint64_t argTaskset)
{
    const uint32_t queue = spu_extract((vec_uint4)argTask, 0);

    (void)argTaskset;
    for (;;) {
        CellSpursLFQueuePopContainer pop;
        element e;
        uint32_t counter, left = 0;
        int rc;

        cellSpursLFQueuePopContainerInitialize(&pop, &e, TAG);
        rc = cellSpursLFQueuePopBegin(queue, &pop);
        if (rc == 0)
            rc = cellSpursLFQueuePopEnd(queue, &pop);
        if (rc)
            return rc;
        if (e.m_requestExit)
            return 0;
        rc = work(&e);
        counter = e.m_eaWorkToDoCounter & ~(uint32_t)PROCESSING;
        if (counter)
            left = count_down(counter, rc ? FAILED : 0);
        if (left == 0 && e.m_eaEventFlag)
            cellSpursEventFlagSet(e.m_eaEventFlag, e.m_eventFlagBits);
    }
}
