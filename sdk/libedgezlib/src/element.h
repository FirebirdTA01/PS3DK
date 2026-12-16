/* How the two kinds of work are packed into a queue element; the same on both
   processors.  The low bits of the counter's address carry the processing.  */
#ifndef PS3DK_EDGEZLIB_ELEMENT_H
#define PS3DK_EDGEZLIB_ELEMENT_H

#include <string.h>
#include <edge/zlib/edgezlib_inflate_queue_element.h>
#include <edge/zlib/edgezlib_deflate_queue_element.h>

static inline void ez_inflate_element(EdgeZlibInflateQueueElement *e, uint32_t in, uint32_t in_size,
                                      uint32_t out, uint32_t skip_begin, uint32_t out_size,
                                      uint32_t skip_end, uint32_t counter, uint32_t event,
                                      uint32_t bits, uint32_t processing)
{
    memset(e, 0, sizeof *e);
    e->m_eaCompressed = in;
    e->m_eaUncompressed = out;
    e->m_compressedSize = in_size;
    e->m_outputUncompPartialBuffSize = out_size;
    e->m_eaWorkToDoCounter = counter | (processing & kEdgeZlibInflateTask_ProcessingMask);
    e->m_eaEventFlag = event;
    e->m_eventFlagBits = (uint16_t)bits;
    e->m_outputUncompSkipBeginSize = (uint16_t)skip_begin;
    e->m_outputUncompSkipEndSize = (uint16_t)skip_end;
}

static inline void ez_deflate_element(EdgeZlibDeflateQueueElement *e, uint32_t in, uint32_t in_size,
                                      uint32_t out, uint32_t out_max, uint32_t out_size,
                                      uint32_t counter, uint32_t event, uint32_t bits,
                                      uint32_t level, uint32_t processing)
{
    memset(e, 0, sizeof *e);
    e->m_eaInputUncompressedData = in;
    e->m_eaOutputCompressedData = out;
    e->m_uncompressedSize = in_size;
    e->m_maxCompressedOutputSize = out_max;
    e->m_eaOutputCompressedSize = out_size;
    e->m_eaWorkToDoCounter = counter | (processing & kEdgeZlibDeflateTask_ProcessingMask);
    e->m_eaEventFlag = event;
    e->m_eventFlagBits = (uint16_t)bits;
    e->m_compressionLevel = (uint8_t)(level > 9 ? 9 : level);
}

#endif
