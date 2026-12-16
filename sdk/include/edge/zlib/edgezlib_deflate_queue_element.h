/* edge/zlib/edgezlib_deflate_queue_element.h - one piece of work for a
   deflate task: compress one segment.  */
#ifndef PS3DK_EDGEZLIB_DEFLATE_QUEUE_ELEMENT_H
#define PS3DK_EDGEZLIB_DEFLATE_QUEUE_ELEMENT_H

#include <edge/edge_stdint.h>

typedef enum EdgeZlibDeflateTaskProcessing {
    kEdgeZlibDeflateTask_DeflateStoreCompressed           = 0,
    kEdgeZlibDeflateTask_DeflateStoreSmallest             = 1,
    kEdgeZlibDeflateTask_DeflateStoreCompressedWithHeader = 2,
    kEdgeZlibDeflateTask_DeflateStoreWhatMask             = 0x1,
    kEdgeZlibDeflateTask_DeflateStoreWithHeaderMask       = 0x2,
    kEdgeZlibDeflateTask_ProcessingMask                   = 0x3
} EdgeZlibDeflateTaskProcessing;

/* The high bit of the size that a task writes: what was stored.  */
typedef enum EdgeZlibDeflateTaskProcessingStored {
    kEdgeZlibDeflateTask_UncompressedWasStored = 0x00000000,
    kEdgeZlibDeflateTask_CompressedWasStored   = 0x80000000,
    kEdgeZlibDeflateTask_HowStoredMask         = 0x80000000
} EdgeZlibDeflateTaskProcessingStored;

/* The high bit of a work counter: a segment of it could not be done.  */
typedef enum EdgeZlibDeflateTaskError {
    kEdgeZlibDeflateTask_ErrorDuringCompression   = 0x80000000,
    kEdgeZlibDeflateTask_NoErrorDuringCompression = 0x00000000,
    kEdgeZlibDeflateTask_CompressionErrorMask     = 0x80000000
} EdgeZlibDeflateTaskError;

typedef struct EdgeZlibDeflateQueueElement {
    uint32_t m_eaInputUncompressedData;
    uint32_t m_eaOutputCompressedData;
    uint32_t m_uncompressedSize;
    uint32_t m_maxCompressedOutputSize;
    uint32_t m_eaOutputCompressedSize;
    uint32_t m_eaWorkToDoCounter;           /* lowest two bits: the processing */
    uint32_t m_eaEventFlag;
    uint16_t m_eventFlagBits;
    uint8_t  m_compressionLevel;
    uint8_t  m_requestExit;
} EdgeZlibDeflateQueueElement __attribute__((aligned(16)));

/* The largest segment, and a buffer that holds its compressed form in any
   case.  */
enum {
    kEdgeZlibDeflateInputBufferMaxSize  = 0x10000,
    kEdgeZlibDeflateOutputBufferMaxSize = 0x10300
};

enum { kEdgeZlibDeflateTask_ExitCodeSuccess = 0 };

#endif
