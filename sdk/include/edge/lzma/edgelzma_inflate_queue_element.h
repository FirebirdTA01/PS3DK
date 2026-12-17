/* edge/lzma/edgelzma_inflate_queue_element.h - one piece of work for an
   inflate task: decompress or copy one segment.  */
#ifndef PS3DK_EDGELZMA_INFLATE_QUEUE_ELEMENT_H
#define PS3DK_EDGELZMA_INFLATE_QUEUE_ELEMENT_H

#include <edge/edge_stdint.h>

typedef enum EdgeLzmaInflateTaskProcessing {
    kEdgeLzmaInflateTask_Memcpy         = 0,
    kEdgeLzmaInflateTask_Inflate        = 1,
    kEdgeLzmaInflateTask_ProcessingMask = 1
} EdgeLzmaInflateTaskProcessing;

/* The high bit of a work counter: a segment of it could not be done.  */
typedef enum EdgeLzmaInflateTaskError {
    kEdgeLzmaInflateTask_ErrorDuringDecompression   = 0x80000000,
    kEdgeLzmaInflateTask_NoErrorDuringDecompression = 0x00000000,
    kEdgeLzmaInflateTask_DecompressionErrorMask     = 0x80000000
} EdgeLzmaInflateTaskError;

typedef struct EdgeLzmaInflateQueueElement {
    uint32_t m_eaCompressed;
    uint32_t m_eaUncompressed;
    uint32_t m_compressedSize;
    uint32_t m_outputUncompPartialBuffSize; /* bytes that are written */
    uint32_t m_eaWorkToDoCounter;           /* lowest bit: the processing */
    uint32_t m_eaEventFlag;
    uint16_t m_eventFlagBits;
    uint16_t m_outputUncompSkipBeginSize;   /* bytes before them, not written */
    uint16_t m_outputUncompSkipEndSize;     /* bytes after them, not written */
    uint8_t  m_properties0;                 /* (pb * 5 + lp) * 9 + lc */
    uint8_t  m_requestExit;
} EdgeLzmaInflateQueueElement __attribute__((aligned(16)));

/* The largest segment, before and after.  */
enum {
    kEdgeLzmaInflateInputBufferMaxSize  = 0x10000,
    kEdgeLzmaInflateOutputBufferMaxSize = 0x10000
};

enum { kEdgeLzmaInflateTask_ExitCodeSuccess = 0 };

#endif
