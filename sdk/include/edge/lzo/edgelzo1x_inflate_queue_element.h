/* edge/lzo/edgelzo1x_inflate_queue_element.h - one piece of work for an
   inflate task: decompress or copy one segment.  */
#ifndef PS3DK_EDGELZO1X_INFLATE_QUEUE_ELEMENT_H
#define PS3DK_EDGELZO1X_INFLATE_QUEUE_ELEMENT_H

#include <edge/edge_stdint.h>

typedef enum EdgeLzo1xInflateTaskProcessing {
    kEdgeLzo1xInflateTask_Memcpy         = 0,
    kEdgeLzo1xInflateTask_Inflate        = 1,
    kEdgeLzo1xInflateTask_ProcessingMask = 1
} EdgeLzo1xInflateTaskProcessing;

/* The high bit of a work counter: a segment of it could not be done.  */
typedef enum EdgeLzo1xInflateTaskError {
    kEdgeLzo1xInflateTask_ErrorDuringDecompression   = 0x80000000,
    kEdgeLzo1xInflateTask_NoErrorDuringDecompression = 0x00000000,
    kEdgeLzo1xInflateTask_DecompressionErrorMask     = 0x80000000
} EdgeLzo1xInflateTaskError;

typedef struct EdgeLzo1xInflateQueueElement {
    uint32_t m_eaCompressed;
    uint32_t m_eaUncompressed;
    uint32_t m_compressedSize;
    uint32_t m_outputUncompPartialBuffSize; /* bytes that are written */
    uint32_t m_eaWorkToDoCounter;           /* lowest bit: the processing */
    uint32_t m_eaEventFlag;
    uint16_t m_eventFlagBits;
    uint16_t m_outputUncompSkipBeginSize;   /* bytes before them, not written */
    uint16_t m_outputUncompSkipEndSize;     /* bytes after them, not written */
    uint8_t  m_requestExit;
    uint8_t  m_pad8;
} EdgeLzo1xInflateQueueElement __attribute__((aligned(16)));

/* The largest segment, after and before: one that does not compress gets
   larger.  */
enum {
    kEdgeLzo1xInflateOutputBufferMaxSize = 0x10000,
    kEdgeLzo1xInflateInputBufferMaxSize  = 0x10000 + 0x10000 / 16 + 64 + 3
};

enum { kEdgeLzo1xInflateTask_ExitCodeSuccess = 0 };

#endif
