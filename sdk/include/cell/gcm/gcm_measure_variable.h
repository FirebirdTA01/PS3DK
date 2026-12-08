#ifndef PS3TC_CELL_GCM_MEASURE_VARIABLE_H
#define PS3TC_CELL_GCM_MEASURE_VARIABLE_H

/* cellGcm<X>Measure(ctx, ...) advances ctx->current by the words cellGcm<X>(ctx, ...)
 * writes, without writing them or calling the context callback; cellGcm<X>MeasureSize(n, ...)
 * returns n plus that count.  These are the commands whose size depends on their
 * arguments (counts, programs, surfaces, textures, strings) or on the 16-byte
 * alignment of ctx->current (the *AlignedPointer forms, which have no MeasureSize).
 * A *Pointer Measure leaves *pointer unchanged.  libgcm_cmd. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void cellGcmFinishMeasure(CellGcmContextData *thisContext, uint32_t ref);
uint32_t cellGcmFinishMeasureSize(uint32_t thisContext, uint32_t ref);
void cellGcmFlushMeasure(CellGcmContextData *thisContext);
uint32_t cellGcmFlushMeasureSize(uint32_t thisContext);
void cellGcmInlineTransferMeasure(CellGcmContextData *thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords, uint8_t location);
uint32_t cellGcmInlineTransferMeasureSize(uint32_t thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords, uint8_t location);
void cellGcmSetClearSurfaceMeasure(CellGcmContextData *thisContext, uint32_t mask);
uint32_t cellGcmSetClearSurfaceMeasureSize(uint32_t thisContext, uint32_t mask);
void cellGcmSetConvertSwizzleFormatMeasure(CellGcmContextData *thisContext, uint32_t dstOffset, uint32_t dstWidth, uint32_t dstHeight, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel, uint32_t mode);
uint32_t cellGcmSetConvertSwizzleFormatMeasureSize(uint32_t thisContext, uint32_t dstOffset, uint32_t dstWidth, uint32_t dstHeight, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel, uint32_t mode);
void cellGcmSetDrawArraysMeasure(CellGcmContextData *thisContext, uint32_t type, uint32_t start, uint32_t count);
uint32_t cellGcmSetDrawArraysMeasureSize(uint32_t thisContext, uint32_t type, uint32_t start, uint32_t count);
void cellGcmSetDrawBeginMeasure(CellGcmContextData *thisContext, uint32_t type);
uint32_t cellGcmSetDrawBeginMeasureSize(uint32_t thisContext, uint32_t type);
void cellGcmSetDrawEndMeasure(CellGcmContextData *thisContext);
uint32_t cellGcmSetDrawEndMeasureSize(uint32_t thisContext);
void cellGcmSetDrawIndexArrayMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t count, uint8_t type, uint8_t location, uint32_t indicies);
uint32_t cellGcmSetDrawIndexArrayMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t count, uint8_t type, uint8_t location, uint32_t indicies);
void cellGcmSetDrawInlineArrayMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t count, const void *data);
uint32_t cellGcmSetDrawInlineArrayMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t count, const void *data);
void cellGcmSetDrawInlineArrayAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer);
void cellGcmSetDrawInlineArrayPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer);
uint32_t cellGcmSetDrawInlineArrayPointerMeasureSize(uint32_t thisContext, uint32_t count, void **pointer);
void cellGcmSetDrawInlineIndexArray16Measure(CellGcmContextData *thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint16_t *data);
uint32_t cellGcmSetDrawInlineIndexArray16MeasureSize(uint32_t thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint16_t *data);
void cellGcmSetDrawInlineIndexArray16AlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer);
void cellGcmSetDrawInlineIndexArray16PointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer);
uint32_t cellGcmSetDrawInlineIndexArray16PointerMeasureSize(uint32_t thisContext, uint32_t count, void **pointer);
void cellGcmSetDrawInlineIndexArray32Measure(CellGcmContextData *thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint32_t *data);
uint32_t cellGcmSetDrawInlineIndexArray32MeasureSize(uint32_t thisContext, uint8_t mode, uint32_t start, uint32_t count, const uint32_t *data);
void cellGcmSetDrawInlineIndexArray32AlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer);
void cellGcmSetDrawInlineIndexArray32PointerMeasure(CellGcmContextData *thisContext, uint32_t count, void **pointer);
uint32_t cellGcmSetDrawInlineIndexArray32PointerMeasureSize(uint32_t thisContext, uint32_t count, void **pointer);
void cellGcmSetFlipMeasure(CellGcmContextData *thisContext, uint8_t id);
uint32_t cellGcmSetFlipMeasureSize(uint32_t thisContext, uint8_t id);
void cellGcmSetFragmentProgramMeasure(CellGcmContextData *thisContext, CGprogram prog, uint32_t offset);
uint32_t cellGcmSetFragmentProgramMeasureSize(uint32_t thisContext, CGprogram prog, uint32_t offset);
void cellGcmSetFragmentProgramControlMeasure(CellGcmContextData *thisContext, CGprogram prog, uint8_t controlTxp, uint8_t reserved0, uint8_t reserved1);
uint32_t cellGcmSetFragmentProgramControlMeasureSize(uint32_t thisContext, CGprogram prog, uint8_t controlTxp, uint8_t reserved0, uint8_t reserved1);
void cellGcmSetFragmentProgramLoadMeasure(CellGcmContextData *thisContext, const CellCgbFragmentProgramConfiguration *conf);
uint32_t cellGcmSetFragmentProgramLoadMeasureSize(uint32_t thisContext, const CellCgbFragmentProgramConfiguration *conf);
void cellGcmSetFragmentProgramLoadLocationMeasure(CellGcmContextData *thisContext, const CellCgbFragmentProgramConfiguration *conf, uint32_t location);
uint32_t cellGcmSetFragmentProgramLoadLocationMeasureSize(uint32_t thisContext, const CellCgbFragmentProgramConfiguration *conf, uint32_t location);
void cellGcmSetFragmentProgramOffsetMeasure(CellGcmContextData *thisContext, CGprogram prog, uint32_t offset, uint32_t location);
uint32_t cellGcmSetFragmentProgramOffsetMeasureSize(uint32_t thisContext, CGprogram prog, uint32_t offset, uint32_t location);
void cellGcmSetFragmentProgramParameterMeasure(CellGcmContextData *thisContext, CGprogram prog, CGparameter param, const float *values, uint32_t addrOffset);
uint32_t cellGcmSetFragmentProgramParameterMeasureSize(uint32_t thisContext, CGprogram prog, CGparameter param, const float *values, uint32_t addrOffset);
void cellGcmSetFragmentProgramParameterPointerMeasure(CellGcmContextData *thisContext, CGprogram prog, CGparameter param, uint32_t offset, uint32_t srcOffset);
uint32_t cellGcmSetFragmentProgramParameterPointerMeasureSize(uint32_t thisContext, CGprogram prog, CGparameter param, uint32_t offset, uint32_t srcOffset);
void cellGcmSetInlineTransferMeasure(CellGcmContextData *thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords);
uint32_t cellGcmSetInlineTransferMeasureSize(uint32_t thisContext, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords);
void cellGcmSetInlineTransferAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t offset, uint32_t count, void **pointer);
void cellGcmSetInlineTransferPointerMeasure(CellGcmContextData *thisContext, uint32_t offset, uint32_t count, void **pointer);
uint32_t cellGcmSetInlineTransferPointerMeasureSize(uint32_t thisContext, uint32_t offset, uint32_t count, void **pointer);
void cellGcmSetNopCommandMeasure(CellGcmContextData *thisContext, uint32_t count);
uint32_t cellGcmSetNopCommandMeasureSize(uint32_t thisContext, uint32_t count);
void cellGcmSetPerfMonMarkerMeasure(CellGcmContextData *thisContext, const char *szString);
uint32_t cellGcmSetPerfMonMarkerMeasureSize(uint32_t thisContext, const char *szString);
void cellGcmSetPerfMonPushMarkerMeasure(CellGcmContextData *thisContext, const char *szString);
uint32_t cellGcmSetPerfMonPushMarkerMeasureSize(uint32_t thisContext, const char *szString);
void cellGcmSetPointSizeMeasure(CellGcmContextData *thisContext, float size);
uint32_t cellGcmSetPointSizeMeasureSize(uint32_t thisContext, float size);
void cellGcmSetPolygonStipplePatternMeasure(CellGcmContextData *thisContext, const uint32_t pattern[32]);
uint32_t cellGcmSetPolygonStipplePatternMeasureSize(uint32_t thisContext, const uint32_t pattern[32]);
void cellGcmSetRenderEnableMeasure(CellGcmContextData *thisContext, uint32_t enable, uint32_t offset);
uint32_t cellGcmSetRenderEnableMeasureSize(uint32_t thisContext, uint32_t enable, uint32_t offset);
void cellGcmSetReportMeasure(CellGcmContextData *thisContext, uint8_t type, uint32_t index);
uint32_t cellGcmSetReportMeasureSize(uint32_t thisContext, uint8_t type, uint32_t index);
void cellGcmSetSkipNopMeasure(CellGcmContextData *thisContext, uint32_t count);
uint32_t cellGcmSetSkipNopMeasureSize(uint32_t thisContext, uint32_t count);
void cellGcmSetSurfaceMeasure(CellGcmContextData *thisContext, const CellGcmSurface *surface);
uint32_t cellGcmSetSurfaceMeasureSize(uint32_t thisContext, const CellGcmSurface *surface);
void cellGcmSetSurfaceWindowMeasure(CellGcmContextData *thisContext, const CellGcmSurface *surface, uint32_t origin, uint32_t pixelCenter);
uint32_t cellGcmSetSurfaceWindowMeasureSize(uint32_t thisContext, const CellGcmSurface *surface, uint32_t origin, uint32_t pixelCenter);
void cellGcmSetTextureMeasure(CellGcmContextData *thisContext, uint8_t index, const CellGcmTexture *texture);
uint32_t cellGcmSetTextureMeasureSize(uint32_t thisContext, uint8_t index, const CellGcmTexture *texture);
void cellGcmSetTextureAddressMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma);
uint32_t cellGcmSetTextureAddressMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma);
void cellGcmSetTextureAddressAnisoBiasMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias);
uint32_t cellGcmSetTextureAddressAnisoBiasMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias);
void cellGcmSetTextureAddressAnisoBiasRemapMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias, uint8_t signedRemap);
uint32_t cellGcmSetTextureAddressAnisoBiasRemapMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias, uint8_t signedRemap);
void cellGcmSetTextureBorderMeasure(CellGcmContextData *thisContext, uint8_t index, const CellGcmTexture *texture, uint8_t border);
uint32_t cellGcmSetTextureBorderMeasureSize(uint32_t thisContext, uint8_t index, const CellGcmTexture *texture, uint8_t border);
void cellGcmSetTextureControlMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso);
uint32_t cellGcmSetTextureControlMeasureSize(uint32_t thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso);
void cellGcmSetTextureControlAlphaKillMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso, uint8_t alphakill);
uint32_t cellGcmSetTextureControlAlphaKillMeasureSize(uint32_t thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso, uint8_t alphakill);
void cellGcmSetTextureFilterMeasure(CellGcmContextData *thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv);
uint32_t cellGcmSetTextureFilterMeasureSize(uint32_t thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv);
void cellGcmSetTextureFilterSignedMeasure(CellGcmContextData *thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv, uint8_t as, uint8_t rs, uint8_t gs, uint8_t bs);
uint32_t cellGcmSetTextureFilterSignedMeasureSize(uint32_t thisContext, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv, uint8_t as, uint8_t rs, uint8_t gs, uint8_t bs);
void cellGcmSetTextureOptimizationMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t slope, uint8_t iso, uint8_t aniso);
uint32_t cellGcmSetTextureOptimizationMeasureSize(uint32_t thisContext, uint8_t index, uint8_t slope, uint8_t iso, uint8_t aniso);
void cellGcmSetTextureRemapMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t remap);
uint32_t cellGcmSetTextureRemapMeasureSize(uint32_t thisContext, uint8_t index, uint32_t remap);
void cellGcmSetTimeStampMeasure(CellGcmContextData *thisContext, uint32_t index);
uint32_t cellGcmSetTimeStampMeasureSize(uint32_t thisContext, uint32_t index);
void cellGcmSetTransferDataMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t dst, uint32_t outpitch, uint32_t src, uint32_t inpitch, uint32_t linelength, uint32_t linecount);
uint32_t cellGcmSetTransferDataMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t dst, uint32_t outpitch, uint32_t src, uint32_t inpitch, uint32_t linelength, uint32_t linecount);
void cellGcmSetTransferImageMeasure(CellGcmContextData *thisContext, uint8_t mode, uint32_t dstOffset, uint32_t dstPitch, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel);
uint32_t cellGcmSetTransferImageMeasureSize(uint32_t thisContext, uint8_t mode, uint32_t dstOffset, uint32_t dstPitch, uint32_t dstX, uint32_t dstY, uint32_t srcOffset, uint32_t srcPitch, uint32_t srcX, uint32_t srcY, uint32_t width, uint32_t height, uint32_t bytesPerPixel);
void cellGcmSetTransferReportDataMeasure(CellGcmContextData *thisContext, uint32_t offset, uint32_t index, uint32_t count);
uint32_t cellGcmSetTransferReportDataMeasureSize(uint32_t thisContext, uint32_t offset, uint32_t index, uint32_t count);
void cellGcmSetUpdateFragmentProgramParameterMeasure(CellGcmContextData *thisContext, uint32_t offset);
uint32_t cellGcmSetUpdateFragmentProgramParameterMeasureSize(uint32_t thisContext, uint32_t offset);
void cellGcmSetVertexProgramMeasure(CellGcmContextData *thisContext, CGprogram prog, void *ucode);
uint32_t cellGcmSetVertexProgramMeasureSize(uint32_t thisContext, CGprogram prog, void *ucode);
void cellGcmSetVertexProgramConstantsMeasure(CellGcmContextData *thisContext, uint32_t start, uint32_t count, const float *data);
uint32_t cellGcmSetVertexProgramConstantsMeasureSize(uint32_t thisContext, uint32_t start, uint32_t count, const float *data);
void cellGcmSetVertexProgramConstantsAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t start, uint32_t count, void **pointer);
void cellGcmSetVertexProgramConstantsPointerMeasure(CellGcmContextData *thisContext, uint32_t start, uint32_t count, void **pointer);
uint32_t cellGcmSetVertexProgramConstantsPointerMeasureSize(uint32_t thisContext, uint32_t start, uint32_t count, void **pointer);
void cellGcmSetVertexProgramLoadMeasure(CellGcmContextData *thisContext, const CellCgbVertexProgramConfiguration *conf, const void *ucode);
uint32_t cellGcmSetVertexProgramLoadMeasureSize(uint32_t thisContext, const CellCgbVertexProgramConfiguration *conf, const void *ucode);
void cellGcmSetVertexProgramLoadSlotMeasure(CellGcmContextData *thisContext, uint32_t loadSlot, uint32_t instCount, const void *ucode);
uint32_t cellGcmSetVertexProgramLoadSlotMeasureSize(uint32_t thisContext, uint32_t loadSlot, uint32_t instCount, const void *ucode);
void cellGcmSetVertexProgramParameterMeasure(CellGcmContextData *thisContext, CGparameter param, const float *values);
uint32_t cellGcmSetVertexProgramParameterMeasureSize(uint32_t thisContext, CGparameter param, const float *values);
void cellGcmSetVertexProgramParameterBlockMeasure(CellGcmContextData *thisContext, uint32_t baseConst, uint32_t constCount, const float *values);
uint32_t cellGcmSetVertexProgramParameterBlockMeasureSize(uint32_t thisContext, uint32_t baseConst, uint32_t constCount, const float *values);
void cellGcmSetVertexProgramParameterBlockAlignedPointerMeasure(CellGcmContextData *thisContext, uint32_t baseConst, uint32_t constCount, void **pointer);
void cellGcmSetVertexProgramParameterBlockPointerMeasure(CellGcmContextData *thisContext, uint32_t baseConst, uint32_t constCount, void **pointer);
uint32_t cellGcmSetVertexProgramParameterBlockPointerMeasureSize(uint32_t thisContext, uint32_t baseConst, uint32_t constCount, void **pointer);
void cellGcmSetVertexTextureMeasure(CellGcmContextData *thisContext, uint8_t index, const CellGcmTexture *texture);
uint32_t cellGcmSetVertexTextureMeasureSize(uint32_t thisContext, uint8_t index, const CellGcmTexture *texture);
void cellGcmSetVertexTextureAddressMeasure(CellGcmContextData *thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt);
uint32_t cellGcmSetVertexTextureAddressMeasureSize(uint32_t thisContext, uint8_t index, uint8_t wraps, uint8_t wrapt);
void cellGcmSetVertexTextureBorderColorMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t color);
uint32_t cellGcmSetVertexTextureBorderColorMeasureSize(uint32_t thisContext, uint8_t index, uint32_t color);
void cellGcmSetVertexTextureControlMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod);
uint32_t cellGcmSetVertexTextureControlMeasureSize(uint32_t thisContext, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod);
void cellGcmSetVertexTextureFilterMeasure(CellGcmContextData *thisContext, uint8_t index, uint16_t bias);
uint32_t cellGcmSetVertexTextureFilterMeasureSize(uint32_t thisContext, uint8_t index, uint16_t bias);
void cellGcmSetWaitFlipMeasure(CellGcmContextData *thisContext);
uint32_t cellGcmSetWaitFlipMeasureSize(uint32_t thisContext);
void cellGcmSetWaitLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value);
uint32_t cellGcmSetWaitLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value);
void cellGcmSetWriteBackEndLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value);
uint32_t cellGcmSetWriteBackEndLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value);
void cellGcmSetWriteCommandLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value);
uint32_t cellGcmSetWriteCommandLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value);
void cellGcmSetWriteTextureLabelMeasure(CellGcmContextData *thisContext, uint8_t index, uint32_t value);
uint32_t cellGcmSetWriteTextureLabelMeasureSize(uint32_t thisContext, uint8_t index, uint32_t value);
void cellGcmTransferDataMeasure(CellGcmContextData *thisContext, uint32_t dst, uint32_t dstPitch, uint32_t src, uint32_t srcPitch, uint32_t bytesPerRow, uint32_t rowCount);
uint32_t cellGcmTransferDataMeasureSize(uint32_t thisContext, uint32_t dst, uint32_t dstPitch, uint32_t src, uint32_t srcPitch, uint32_t bytesPerRow, uint32_t rowCount);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_GCM_MEASURE_VARIABLE_H */
