/* edge/lzo/edgelzo1x_deflate_queue_element.h - one piece of work for a
   deflate task: compress one segment.  */
#ifndef PS3DK_EDGELZO1X_DEFLATE_QUEUE_ELEMENT_H
#define PS3DK_EDGELZO1X_DEFLATE_QUEUE_ELEMENT_H

#include <edge/edge_stdint.h>

typedef enum EdgeLzo1xDeflateTaskProcessing {
    kEdgeLzo1xDeflateTask_DeflateStoreCompressed = 0,
    kEdgeLzo1xDeflateTask_DeflateStoreSmallest   = 1,
    kEdgeLzo1xDeflateTask_DeflateStoreWhatMask   = 0x1,
    kEdgeLzo1xDeflateTask_ProcessingMask         = 0x1
} EdgeLzo1xDeflateTaskProcessing;

/* The high bit of the size that a task writes: what was stored.  */
typedef enum EdgeLzo1xDeflateTaskProcessingStored {
    kEdgeLzo1xDeflateTask_UncompressedWasStored = 0x00000000,
    kEdgeLzo1xDeflateTask_CompressedWasStored   = 0x80000000,
    kEdgeLzo1xDeflateTask_HowStoredMask         = 0x80000000
} EdgeLzo1xDeflateTaskProcessingStored;

/* The high bit of a work counter: a segment of it could not be done.  */
typedef enum EdgeLzo1xDeflateTaskError {
    kEdgeLzo1xDeflateTask_ErrorDuringCompression   = 0x80000000,
    kEdgeLzo1xDeflateTask_NoErrorDuringCompression = 0x00000000,
    kEdgeLzo1xDeflateTask_CompressionErrorMask     = 0x80000000
} EdgeLzo1xDeflateTaskError;

typedef struct EdgeLzo1xDeflateQueueElement {
    uint32_t m_eaInputUncompressedData;
    uint32_t m_eaOutputCompressedData;
    uint32_t m_uncompressedSize;
    uint32_t m_maxCompressedOutputSize;
    uint32_t m_eaOutputCompressedSize;
    uint32_t m_eaWorkToDoCounter;           /* lowest bit: the processing */
    uint32_t m_eaEventFlag;
    uint16_t m_eventFlagBits;
    uint8_t  m_requestExit;
    uint8_t  m_pad8;
} EdgeLzo1xDeflateQueueElement __attribute__((aligned(16)));

/* The largest segment, and a buffer that holds its compressed form in any
   case.  */
enum {
    kEdgeLzo1xDeflateInputBufferMaxSize  = 0x10000,
    kEdgeLzo1xDeflateOutputBufferMaxSize = 0x10000 + 0x10000 / 16 + 64 + 3
};

enum { kEdgeLzo1xDeflateTask_ExitCodeSuccess = 0 };

#endif
