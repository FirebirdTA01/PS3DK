/* The queues, tasks and transfers are the same for the three libraries; they
   are compiled once for each, with EDGE_ZLIB, EDGE_LZMA or EDGE_LZO1X defined.
   Q(x), T(x) and K(x) give the public names; the words in capitals are the
   parameters that only one library has.  */
#ifndef PS3DK_EDGE_FAMILY_H
#define PS3DK_EDGE_FAMILY_H

#define PASTE_(a, b) a##b
#define PASTE(a, b) PASTE_(a, b)

#if defined EDGE_ZLIB
# define FAMILY Zlib
# define FAMILY_NAME "edgezlib"
# define INFLATE_ELF ps3dk_edgezlib_inflate_task_elf
# define DEFLATE_ELF ps3dk_edgezlib_deflate_task_elf
# ifdef __SPU__
#  include <edge/zlib/edgezlib_spu.h>
# else
#  include <edge/zlib/edgezlib_ppu.h>
# endif
#elif defined EDGE_LZMA
# define FAMILY Lzma
# define FAMILY_NAME "edgelzma"
# define INFLATE_ELF ps3dk_edgelzma_inflate_task_elf
# ifdef __SPU__
#  include <edge/lzma/edgelzma_spu.h>
# else
#  include <edge/lzma/edgelzma_ppu.h>
# endif
#elif defined EDGE_LZO1X
# define FAMILY Lzo1x
# define FAMILY_NAME "edgelzo"
# define INFLATE_ELF ps3dk_edgelzo_inflate_task_elf
# define DEFLATE_ELF ps3dk_edgelzo_deflate_task_elf
# ifdef __SPU__
#  include <edge/lzo/edgelzo_spu.h>
# else
#  include <edge/lzo/edgelzo_ppu.h>
# endif
#else
# error "define EDGE_ZLIB, EDGE_LZMA or EDGE_LZO1X"
#endif

#define Q(name) PASTE(PASTE(edge, FAMILY), name)
#define T(name) PASTE(PASTE(Edge, FAMILY), name)
#define K(name) PASTE(PASTE(kEdge, FAMILY), name)

/* Local store to main memory at any address.  */
#if defined EDGE_ZLIB
# define PUT_UNALIGNED _edgeZlibUnalignedLargeDmaPut
#elif defined EDGE_LZMA
# define PUT_UNALIGNED _edgeLzmaUnalignedLargeDmaPut
#else
# define PUT_UNALIGNED _edgeLzoUnalignedLargeDmaPut
#endif

/* LZMA: the first property byte goes along in the element.  */
#ifdef EDGE_LZMA
# define PROPERTIES const unsigned char *pProperties, uint32_t propertiesSize,
# define SET_PROPERTIES(e) ((e)->m_properties0 = propertiesSize ? pProperties[0] : 0xff)
# define ELEMENT_PROPERTIES(e) &(e)->m_properties0, 1,
#else
# define PROPERTIES
# define SET_PROPERTIES(e) ((void)0)
# define ELEMENT_PROPERTIES(e)
#endif

/* zlib: how hard the encoder looks for matches.  */
#ifdef EDGE_ZLIB
# define LEVEL uint32_t level,
# define LEVEL_ARGUMENT , level
# define ELEMENT_LEVEL(e) (e)->m_compressionLevel,
# define FETCH_DEFLATE edgeZlibFetchAndDeflateRawData
# define SET_LEVEL(e) ((e)->m_compressionLevel = (uint8_t)(level > 9 ? 9 : level))
#else
# define LEVEL
# define LEVEL_ARGUMENT
# define ELEMENT_LEVEL(e)
# define SET_LEVEL(e) ((void)0)
#endif

/* LZO has the same function, for its task only.  */
#ifdef EDGE_LZO1X
# define FETCH_DEFLATE _ps3dk_edgelzo_fetch_deflate
# ifdef __SPU__
int FETCH_DEFLATE(uint32_t eaOutputCompressedData, uint32_t maxCompressedOutputSize,
    uint32_t eaCompressedSize, uint32_t eaInputUncompressedData,
    uint32_t uncompressedSize, uint32_t dmaTag,
    unsigned char *pLsInputTempBuffer, uint32_t inputTempBuffSize,
    unsigned char *pLsOutputTempBuffer, uint32_t outputTempBuffSize,
    EdgeLzo1xDeflateTaskProcessing taskProcessing);
# endif
#endif

/* The largest input of an inflate task: what the deflate task can make of
   64 KB that do not compress.  */
#ifdef EDGE_ZLIB
# define INFLATE_INPUT_MAX kEdgeZlibDeflateOutputBufferMaxSize
#else
# define INFLATE_INPUT_MAX K(InflateInputBufferMaxSize)
#endif

#endif
