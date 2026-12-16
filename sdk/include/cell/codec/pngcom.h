/* cell/codec/pngcom.h — shared PNG ancillary chunk types. Independent.
   PRXPTR on pointer fields that cross SPRX boundary. */
#ifndef __PS3DK_CELL_CODEC_PNGCOM_H__
#define __PS3DK_CELL_CODEC_PNGCOM_H__
#include <stdint.h>
#ifdef __PPU__
#include <ppu-types.h>
#else
#ifndef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#endif
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef enum CellPngTxtType { CELL_PNG_TEXT=0, CELL_PNG_ZTXT=1, CELL_PNG_ITXT=2 } CellPngTxtType;
typedef struct CellPngPLTEentry { uint8_t red,green,blue; } CellPngPLTEentry;
typedef struct CellPngPaletteEntries { uint16_t red,green,blue,alpha,frequency; } CellPngPaletteEntries;
typedef struct CellPngSPLTentry { char *paletteName ATTRIBUTE_PRXPTR; uint8_t sampleDepth; CellPngPaletteEntries *paletteEntries ATTRIBUTE_PRXPTR; uint32_t paletteEntriesNumber; } CellPngSPLTentry;
typedef enum CellPngUnknownLocation { CELL_PNG_BEFORE_PLTE=1, CELL_PNG_BEFORE_IDAT=2, CELL_PNG_AFTER_IDAT=8 } CellPngUnknownLocation;
typedef struct CellPngTextInfo { CellPngTxtType txtType; char *keyword ATTRIBUTE_PRXPTR, *text ATTRIBUTE_PRXPTR; uint32_t textLength; char *languageTag ATTRIBUTE_PRXPTR, *translatedKeyword ATTRIBUTE_PRXPTR; } CellPngTextInfo;
typedef struct CellPngPLTE { uint32_t paletteEntriesNumber; CellPngPLTEentry *paletteEntries ATTRIBUTE_PRXPTR; } CellPngPLTE;
typedef struct CellPngGAMA { double gamma; } CellPngGAMA;
typedef struct CellPngSRGB { uint32_t renderingIntent; } CellPngSRGB;
typedef struct CellPngICCP { char *profileName ATTRIBUTE_PRXPTR, *profile ATTRIBUTE_PRXPTR; uint32_t profileLength; } CellPngICCP;
typedef struct CellPngSBIT { uint32_t red,green,blue,gray,alpha; } CellPngSBIT;
typedef struct CellPngTRNS { char *alphaForPaletteIndex ATTRIBUTE_PRXPTR; uint32_t alphaForPaletteIndexNumber; uint16_t red,green,blue,gray; } CellPngTRNS;
typedef struct CellPngHIST { uint16_t *histgramEntries ATTRIBUTE_PRXPTR; uint32_t histgramEntriesNumber; } CellPngHIST;
typedef struct CellPngTIME { uint16_t year; uint8_t month,day,hour,minute,second; } CellPngTIME;
typedef struct CellPngBKGD { uint8_t paletteIndex; uint32_t red,green,blue,gray; } CellPngBKGD;
typedef struct CellPngSPLT { CellPngSPLTentry *sPLTentries ATTRIBUTE_PRXPTR; uint32_t sPLTentriesNumber; } CellPngSPLT;
typedef struct CellPngOFFS { int32_t xPosition,yPosition; uint32_t unitSpecifier; } CellPngOFFS;
typedef struct CellPngPHYS { uint32_t xAxis,yAxis,unitSpecifier; } CellPngPHYS;
typedef struct CellPngSCAL { uint32_t unitSpecifier; double pixelWidth,pixelHeight; } CellPngSCAL;
typedef struct CellPngCHRM { double whitePointX,whitePointY,redX,redY,greenX,greenY,blueX,blueY; } CellPngCHRM;
/* CellPngPCAL.parameter is an array of 32-bit PRX string pointers, so the
 * element type is narrowed too, not only the pointer to the array. */
typedef char *__ps3dk_png_pcal_parameter ATTRIBUTE_PRXPTR;
typedef struct CellPngPCAL { char *calibrationName ATTRIBUTE_PRXPTR; int32_t x0,x1; uint32_t equationType,numberOfParameters; char *unitName ATTRIBUTE_PRXPTR; __ps3dk_png_pcal_parameter *parameter ATTRIBUTE_PRXPTR; } CellPngPCAL;
typedef struct CellPngUnknownChunk { char chunkType[5]; char *chunkData ATTRIBUTE_PRXPTR; uint32_t length; CellPngUnknownLocation location; } CellPngUnknownChunk;
#ifdef __cplusplus
}
#endif
#endif
