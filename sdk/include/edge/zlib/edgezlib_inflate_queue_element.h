/* edge/zlib/edgezlib_inflate_queue_element.h - one piece of work for an
   inflate task: decompress or copy one segment.  */
#ifndef PS3DK_EDGEZLIB_INFLATE_QUEUE_ELEMENT_H
#define PS3DK_EDGEZLIB_INFLATE_QUEUE_ELEMENT_H

#include <edge/edge_stdint.h>

typedef enum EdgeZlibInflateTaskProcessing {
    kEdgeZlibInflateTask_Memcpy         = 0,
    kEdgeZlibInflateTask_Inflate        = 1,
    kEdgeZlibInflateTask_ProcessingMask = 1
} EdgeZlibInflateTaskProcessing;

/* The high bit of a work counter: a segment of it could not be done.  */
typedef enum EdgeZlibInflateTaskError {
    kEdgeZlibInflateTask_ErrorDuringDecompression   = 0x80000000,
    kEdgeZlibInflateTask_NoErrorDuringDecompression = 0x00000000,
    kEdgeZlibInflateTask_DecompressionErrorMask     = 0x80000000
} EdgeZlibInflateTaskError;

typedef struct EdgeZlibInflateQueueElement {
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
} EdgeZlibInflateQueueElement __attribute__((aligned(16)));

/* The largest segment, before and after.  */
enum {
    kEdgeZlibInflateInputBufferMaxSize  = 0x10000,
    kEdgeZlibInflateOutputBufferMaxSize = 0x10000
};

enum { kEdgeZlibInflateTask_ExitCodeSuccess = 0 };

#endif
