/*
 * PS3 Custom Toolchain — <cell/gcm/gcm_cmd_overloads.h>
 *
 * C++ overloads: every context-taking cellGcm* command has a sibling
 * without the leading CellGcmContextData * argument, which forwards the
 * call through gCellGcmCurrentContext.
 *
 * Written by hand.  tests/sdk/gcm-contextless-overloads-test.sh fails when
 * a command has no such sibling.
 */

#ifndef PS3TC_CELL_GCM_CMD_OVERLOADS_H
#define PS3TC_CELL_GCM_CMD_OVERLOADS_H

#ifdef __cplusplus

#include <cell/gcm/gcm_command_c.h>

static inline void cellGcmFlush(void)
{ cellGcmFlush(gCellGcmCurrentContext); }

static inline void cellGcmFlushUnsafe(void)
{ cellGcmFlushUnsafe(gCellGcmCurrentContext); }

static inline void cellGcmFinish(uint32_t ref)
{ cellGcmFinish(gCellGcmCurrentContext, ref); }

static inline void cellGcmFinishUnsafe(uint32_t ref)
{ cellGcmFinishUnsafe(gCellGcmCurrentContext, ref); }

static inline void cellGcmSetReferenceCommand(uint32_t ref)
{ cellGcmSetReferenceCommand(gCellGcmCurrentContext, ref); }

static inline void cellGcmSetSurface(const CellGcmSurface *surface)
{ cellGcmSetSurface(gCellGcmCurrentContext, surface); }

static inline void cellGcmSetSurfaceWindow(const CellGcmSurface *surface, uint32_t origin, uint32_t pixelCenter)
{ cellGcmSetSurfaceWindow(gCellGcmCurrentContext, surface, origin, pixelCenter); }

static inline void cellGcmSetTransferReportData(uint32_t offset, uint32_t index, uint32_t count)
{ cellGcmSetTransferReportData(gCellGcmCurrentContext, offset, index, count); }

static inline void cellGcmSetPerfMonTrigger(void)
{ cellGcmSetPerfMonTrigger(gCellGcmCurrentContext); }

static inline void cellGcmSetPerfMonMarker(const char *szString)
{ cellGcmSetPerfMonMarker(gCellGcmCurrentContext, szString); }

static inline void cellGcmSetPerfMonPushMarker(const char *szString)
{ cellGcmSetPerfMonPushMarker(gCellGcmCurrentContext, szString); }

static inline void cellGcmSetPerfMonPopMarker(void)
{ cellGcmSetPerfMonPopMarker(gCellGcmCurrentContext); }

static inline void cellGcmSetClearColor(uint32_t color)
{ cellGcmSetClearColor(gCellGcmCurrentContext, color); }

static inline void cellGcmSetClearDepthStencil(uint32_t value)
{ cellGcmSetClearDepthStencil(gCellGcmCurrentContext, value); }

static inline void cellGcmSetClearSurface(uint32_t mask)
{ cellGcmSetClearSurface(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetWaitLabel(uint8_t index, uint32_t value)
{ cellGcmSetWaitLabel(gCellGcmCurrentContext, index, value); }

static inline void cellGcmSetWriteCommandLabel(uint8_t index, uint32_t value)
{ cellGcmSetWriteCommandLabel(gCellGcmCurrentContext, index, value); }

static inline void cellGcmSetWriteBackEndLabel(uint8_t index, uint32_t value)
{ cellGcmSetWriteBackEndLabel(gCellGcmCurrentContext, index, value); }

static inline void cellGcmSetWriteTextureLabel(uint8_t index, uint32_t value)
{ cellGcmSetWriteTextureLabel(gCellGcmCurrentContext, index, value); }

static inline void cellGcmSetJumpCommand(uint32_t offset)
{ cellGcmSetJumpCommand(gCellGcmCurrentContext, offset); }

static inline void cellGcmSetCallCommand(uint32_t offset)
{ cellGcmSetCallCommand(gCellGcmCurrentContext, offset); }

static inline void cellGcmSetReturnCommand(void)
{ cellGcmSetReturnCommand(gCellGcmCurrentContext); }

static inline void cellGcmSetNopCommand(uint32_t count)
{ cellGcmSetNopCommand(gCellGcmCurrentContext, count); }

static inline void cellGcmSetFrontPolygonMode(uint32_t mode)
{ cellGcmSetFrontPolygonMode(gCellGcmCurrentContext, mode); }

static inline void cellGcmSetBackPolygonMode(uint32_t mode)
{ cellGcmSetBackPolygonMode(gCellGcmCurrentContext, mode); }

static inline void cellGcmSetColorMask(uint32_t mask)
{ cellGcmSetColorMask(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetColorMaskMrt(uint32_t mask)
{ cellGcmSetColorMaskMrt(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetDepthFunc(uint32_t func)
{ cellGcmSetDepthFunc(gCellGcmCurrentContext, func); }

static inline void cellGcmSetDepthTestEnable(uint32_t enable)
{ cellGcmSetDepthTestEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetDepthMask(uint32_t mask)
{ cellGcmSetDepthMask(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetDepthBoundsTestEnable(uint32_t enable)
{ cellGcmSetDepthBoundsTestEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetDepthBounds(float zMin, float zMax)
{ cellGcmSetDepthBounds(gCellGcmCurrentContext, zMin, zMax); }

static inline void cellGcmSetLineWidth(uint32_t width)
{ cellGcmSetLineWidth(gCellGcmCurrentContext, width); }

static inline void cellGcmSetLineStippleEnable(uint32_t enable)
{ cellGcmSetLineStippleEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetLineStipplePattern(const uint16_t *pattern, uint8_t factor)
{ cellGcmSetLineStipplePattern(gCellGcmCurrentContext, pattern, factor); }

static inline void cellGcmSetClipMinMax(float min, float max)
{ cellGcmSetClipMinMax(gCellGcmCurrentContext, min, max); }

static inline void cellGcmSetAnisoSpread(uint8_t index, uint8_t reduceSamplesEnable,
                                         uint8_t hReduceSamplesEnable, uint8_t vReduceSamplesEnable,
                                         uint8_t spacingSelect, uint8_t hSpacingSelect, uint8_t vSpacingSelect)
{ cellGcmSetAnisoSpread(gCellGcmCurrentContext, index, reduceSamplesEnable, hReduceSamplesEnable,
                        vReduceSamplesEnable, spacingSelect, hSpacingSelect, vSpacingSelect); }

static inline void cellGcmSetNotify(void)
{ cellGcmSetNotify(gCellGcmCurrentContext); }

static inline void cellGcmSetNotifyIndex(uint32_t index)
{ cellGcmSetNotifyIndex(gCellGcmCurrentContext, index); }

static inline void cellGcmSetAntiAliasingControl(uint32_t enable, uint32_t alphaToCoverage,
                                                 uint32_t alphaToOne, uint32_t sampleMask)
{ cellGcmSetAntiAliasingControl(gCellGcmCurrentContext, enable, alphaToCoverage, alphaToOne, sampleMask); }

static inline void cellGcmSetBlendEnable(uint32_t enable)
{ cellGcmSetBlendEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetBlendFunc(uint16_t sfcolor, uint16_t dfcolor,
                                       uint16_t sfalpha, uint16_t dfalpha)
{ cellGcmSetBlendFunc(gCellGcmCurrentContext, sfcolor, dfcolor, sfalpha, dfalpha); }

static inline void cellGcmSetBlendEquation(uint16_t color, uint16_t alpha)
{ cellGcmSetBlendEquation(gCellGcmCurrentContext, color, alpha); }

static inline void cellGcmSetBlendColor(uint32_t color0, uint32_t color1)
{ cellGcmSetBlendColor(gCellGcmCurrentContext, color0, color1); }

static inline void cellGcmSetDitherEnable(uint32_t enable)
{ cellGcmSetDitherEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetLogicOp(uint32_t op)
{ cellGcmSetLogicOp(gCellGcmCurrentContext, op); }

static inline void cellGcmSetLogicOpEnable(uint32_t enable)
{ cellGcmSetLogicOpEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetShadeModel(uint32_t model)
{ cellGcmSetShadeModel(gCellGcmCurrentContext, model); }

static inline void cellGcmSetShadeMode(uint32_t mode)
{ cellGcmSetShadeMode(gCellGcmCurrentContext, mode); }

static inline void cellGcmSetFogMode(uint32_t mode)
{ cellGcmSetFogMode(gCellGcmCurrentContext, mode); }

static inline void cellGcmSetFogParams(float p0, float p1)
{ cellGcmSetFogParams(gCellGcmCurrentContext, p0, p1); }

static inline void cellGcmSetViewport(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                      float min_z, float max_z,
                                      const float scale[4], const float offset[4])
{ cellGcmSetViewport(gCellGcmCurrentContext, x, y, w, h, min_z, max_z, scale, offset); }

static inline void cellGcmSetScissor(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{ cellGcmSetScissor(gCellGcmCurrentContext, x, y, w, h); }

static inline void cellGcmSetTexture(uint8_t index, const CellGcmTexture *texture)
{ cellGcmSetTexture(gCellGcmCurrentContext, index, texture); }

static inline void cellGcmSetTextureControl(uint8_t index, uint32_t enable,
                                            uint16_t minlod, uint16_t maxlod,
                                            uint8_t maxaniso)
{ cellGcmSetTextureControl(gCellGcmCurrentContext, index, enable, minlod, maxlod, maxaniso); }

static inline void cellGcmSetTextureFilter(uint8_t index, uint16_t bias,
                                           uint8_t min, uint8_t mag, uint8_t conv)
{ cellGcmSetTextureFilter(gCellGcmCurrentContext, index, bias, min, mag, conv); }

static inline void cellGcmSetTextureAddress(uint8_t index,
                                            uint8_t wraps, uint8_t wrapt, uint8_t wrapr,
                                            uint8_t unsignedRemap, uint8_t zfunc,
                                            uint8_t gamma)
{ cellGcmSetTextureAddress(gCellGcmCurrentContext, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma); }

static inline void cellGcmSetTextureBorderColor(uint8_t index, uint32_t color)
{ cellGcmSetTextureBorderColor(gCellGcmCurrentContext, index, color); }

static inline void cellGcmSetTextureBorder(uint8_t index, const CellGcmTexture *texture, uint8_t border)
{ cellGcmSetTextureBorder(gCellGcmCurrentContext, index, texture, border); }

static inline void cellGcmSetTextureRemap(uint8_t index, uint32_t remap)
{ cellGcmSetTextureRemap(gCellGcmCurrentContext, index, remap); }

static inline void cellGcmSetTextureAddressAnisoBiasRemap(uint8_t index, uint8_t wraps, uint8_t wrapt,
                                                          uint8_t wrapr, uint8_t unsignedRemap,
                                                          uint8_t zfunc, uint8_t gamma, uint8_t anisoBias,
                                                          uint8_t signedRemap)
{ cellGcmSetTextureAddressAnisoBiasRemap(gCellGcmCurrentContext, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias, signedRemap); }

static inline void cellGcmSetTextureControlAlphaKill(uint8_t index, uint32_t enable, uint16_t minlod,
                                                     uint16_t maxlod, uint8_t maxaniso, uint8_t alphakill)
{ cellGcmSetTextureControlAlphaKill(gCellGcmCurrentContext, index, enable, minlod, maxlod, maxaniso, alphakill); }

static inline void cellGcmSetTextureFilterSigned(uint8_t index, uint16_t bias, uint8_t min, uint8_t mag,
                                                 uint8_t conv, uint8_t as, uint8_t rs, uint8_t gs, uint8_t bs)
{ cellGcmSetTextureFilterSigned(gCellGcmCurrentContext, index, bias, min, mag, conv, as, rs, gs, bs); }

static inline void cellGcmSetVertexTextureAddress(uint8_t index, uint8_t wraps, uint8_t wrapt)
{ cellGcmSetVertexTextureAddress(gCellGcmCurrentContext, index, wraps, wrapt); }

static inline void cellGcmSetVertexTextureFilter(uint8_t index, uint16_t bias)
{ cellGcmSetVertexTextureFilter(gCellGcmCurrentContext, index, bias); }

static inline void cellGcmSetVertexTextureControl(uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod)
{ cellGcmSetVertexTextureControl(gCellGcmCurrentContext, index, enable, minlod, maxlod); }

static inline void cellGcmSetVertexTextureBorderColor(uint8_t index, uint32_t color)
{ cellGcmSetVertexTextureBorderColor(gCellGcmCurrentContext, index, color); }

static inline void cellGcmSetTimeStamp(uint32_t index)
{ cellGcmSetTimeStamp(gCellGcmCurrentContext, index); }

static inline void cellGcmSetCullFace(uint32_t cfm)
{ cellGcmSetCullFace(gCellGcmCurrentContext, cfm); }

static inline void cellGcmSetFrontFace(uint32_t dir)
{ cellGcmSetFrontFace(gCellGcmCurrentContext, dir); }

static inline void cellGcmSetCullFaceEnable(uint32_t enable)
{ cellGcmSetCullFaceEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetZcullStatsEnable(uint32_t enable)
{ cellGcmSetZcullStatsEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetZcullLimit(uint16_t moveForwardLimit, uint16_t pushBackLimit)
{ cellGcmSetZcullLimit(gCellGcmCurrentContext, moveForwardLimit, pushBackLimit); }

static inline void cellGcmSetClearZcullSurface(uint32_t depth, uint32_t stencil)
{ cellGcmSetClearZcullSurface(gCellGcmCurrentContext, depth, stencil); }

static inline void cellGcmSetUserClipPlaneControl(uint32_t plane0, uint32_t plane1,
                                                  uint32_t plane2, uint32_t plane3,
                                                  uint32_t plane4, uint32_t plane5)
{ cellGcmSetUserClipPlaneControl(gCellGcmCurrentContext, plane0, plane1, plane2, plane3, plane4, plane5); }

static inline void cellGcmSetDrawArrays(uint32_t type, uint32_t start, uint32_t count)
{ cellGcmSetDrawArrays(gCellGcmCurrentContext, type, start, count); }

static inline void cellGcmSetDrawIndexArray(uint8_t mode, uint32_t count,
                                            uint8_t type, uint8_t location,
                                            uint32_t indicies)
{ cellGcmSetDrawIndexArray(gCellGcmCurrentContext, mode, count, type, location, indicies); }

static inline void cellGcmSetDrawBegin(uint32_t type)
{ cellGcmSetDrawBegin(gCellGcmCurrentContext, type); }

static inline void cellGcmSetDrawEnd(void)
{ cellGcmSetDrawEnd(gCellGcmCurrentContext); }

static inline void cellGcmSetVertexData4f(uint8_t index, const float v[4])
{ cellGcmSetVertexData4f(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexDataArray(uint8_t index, uint16_t frequency,
                                             uint8_t stride, uint8_t size,
                                             uint8_t type, uint8_t location,
                                             uint32_t offset)
{ cellGcmSetVertexDataArray(gCellGcmCurrentContext, index, frequency, stride, size, type, location, offset); }

static inline void cellGcmSetVertexAttribInputMask(uint16_t mask)
{ cellGcmSetVertexAttribInputMask(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetVertexAttribOutputMask(uint32_t mask)
{ cellGcmSetVertexAttribOutputMask(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetVertexProgramConstants(uint32_t start, uint32_t count,
                                                    const float *data)
{ cellGcmSetVertexProgramConstants(gCellGcmCurrentContext, start, count, data); }

static inline void cellGcmSetFragmentProgramGammaEnable(uint32_t enable)
{ cellGcmSetFragmentProgramGammaEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetInvalidateVertexCache(void)
{ cellGcmSetInvalidateVertexCache(gCellGcmCurrentContext); }

static inline void cellGcmSetInvalidateTextureCache(uint32_t type)
{ cellGcmSetInvalidateTextureCache(gCellGcmCurrentContext, type); }

static inline void cellGcmSetTransferDataMode(uint8_t mode)
{ cellGcmSetTransferDataMode(gCellGcmCurrentContext, mode); }

static inline void cellGcmSetTransferDataOffset(uint32_t dst, uint32_t src)
{ cellGcmSetTransferDataOffset(gCellGcmCurrentContext, dst, src); }

static inline void cellGcmSetTransferDataFormat(int32_t inpitch, int32_t outpitch,
                                                uint32_t linelength, uint32_t linecount,
                                                uint8_t inbytes, uint8_t outbytes)
{ cellGcmSetTransferDataFormat(gCellGcmCurrentContext, inpitch, outpitch, linelength, linecount, inbytes, outbytes); }

static inline void cellGcmSetTransferData(uint8_t mode, uint32_t dst, uint32_t outpitch,
                                          uint32_t src, uint32_t inpitch,
                                          uint32_t linelength, uint32_t linecount)
{ cellGcmSetTransferData(gCellGcmCurrentContext, mode, dst, outpitch, src, inpitch, linelength, linecount); }

static inline void cellGcmSetTransferImage(uint8_t mode,
                                           uint32_t dstOffset, uint32_t dstPitch,
                                           uint32_t dstX, uint32_t dstY,
                                           uint32_t srcOffset, uint32_t srcPitch,
                                           uint32_t srcX, uint32_t srcY,
                                           uint32_t width, uint32_t height,
                                           uint32_t bytesPerPixel)
{ cellGcmSetTransferImage(gCellGcmCurrentContext, mode, dstOffset, dstPitch, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel); }

static inline void cellGcmSetTransferScaleMode(uint8_t mode, uint8_t surface)
{ cellGcmSetTransferScaleMode(gCellGcmCurrentContext, mode, surface); }

static inline void cellGcmSetTransferScaleSurface(const CellGcmTransferScale *scale,
                                                  const CellGcmTransferSurface *surface)
{ cellGcmSetTransferScaleSurface(gCellGcmCurrentContext, scale, surface); }

static inline void cellGcmSetTransferScaleSwizzle(const CellGcmTransferScale *scale,
                                                  const CellGcmTransferSwizzle *swizzle)
{ cellGcmSetTransferScaleSwizzle(gCellGcmCurrentContext, scale, swizzle); }

static inline void cellGcmSetPolySmoothEnable(uint32_t enable)
{ cellGcmSetPolySmoothEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetTextureAddressAnisoBias(uint8_t index, uint8_t wraps, uint8_t wrapt,
                                                     uint8_t wrapr, uint8_t unsignedRemap,
                                                     uint8_t zfunc, uint8_t gamma, uint8_t anisoBias)
{ cellGcmSetTextureAddressAnisoBias(gCellGcmCurrentContext, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias); }

static inline void cellGcmSetTextureOptimization(uint8_t index, uint8_t slope, uint8_t iso, uint8_t aniso)
{ cellGcmSetTextureOptimization(gCellGcmCurrentContext, index, slope, iso, aniso); }

static inline void cellGcmSetVertexTexture(uint8_t index, const CellGcmTexture *texture)
{ cellGcmSetVertexTexture(gCellGcmCurrentContext, index, texture); }

static inline void cellGcmReserveMethodSize(uint32_t size)
{ cellGcmReserveMethodSize(gCellGcmCurrentContext, size); }

static inline void cellGcmSetLineSmoothEnable(uint32_t enable)
{ cellGcmSetLineSmoothEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetDrawInlineArray(uint8_t mode, uint32_t count, const void *data)
{ cellGcmSetDrawInlineArray(gCellGcmCurrentContext, mode, count, data); }

static inline void cellGcmSetDrawInlineIndexArray32(uint8_t mode, uint32_t start, uint32_t count, const uint32_t *data)
{ cellGcmSetDrawInlineIndexArray32(gCellGcmCurrentContext, mode, start, count, data); }

static inline void cellGcmSetDrawInlineIndexArray16(uint8_t mode, uint32_t start, uint32_t count, const uint16_t *data)
{ cellGcmSetDrawInlineIndexArray16(gCellGcmCurrentContext, mode, start, count, data); }

static inline void cellGcmSetDrawInlineArrayPointer(uint32_t count, void **pointer)
{ cellGcmSetDrawInlineArrayPointer(gCellGcmCurrentContext, count, pointer); }

static inline void cellGcmSetDrawInlineIndexArray32Pointer(uint32_t count, void **pointer)
{ cellGcmSetDrawInlineIndexArray32Pointer(gCellGcmCurrentContext, count, pointer); }

static inline void cellGcmSetDrawInlineIndexArray16Pointer(uint32_t count, void **pointer)
{ cellGcmSetDrawInlineIndexArray16Pointer(gCellGcmCurrentContext, count, pointer); }

static inline void cellGcmSetDrawInlineArrayAlignedPointer(uint32_t count, void **pointer)
{ cellGcmSetDrawInlineArrayAlignedPointer(gCellGcmCurrentContext, count, pointer); }

static inline void cellGcmSetDrawInlineIndexArray32AlignedPointer(uint32_t count, void **pointer)
{ cellGcmSetDrawInlineIndexArray32AlignedPointer(gCellGcmCurrentContext, count, pointer); }

static inline void cellGcmSetDrawInlineIndexArray16AlignedPointer(uint32_t count, void **pointer)
{ cellGcmSetDrawInlineIndexArray16AlignedPointer(gCellGcmCurrentContext, count, pointer); }

static inline void cellGcmSetStencilTestEnable(uint32_t enable)
{ cellGcmSetStencilTestEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetTwoSidedStencilTestEnable(uint32_t enable)
{ cellGcmSetTwoSidedStencilTestEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetStencilFunc(uint32_t func, int32_t ref, uint32_t mask)
{ cellGcmSetStencilFunc(gCellGcmCurrentContext, func, ref, mask); }

static inline void cellGcmSetStencilOp(uint32_t fail, uint32_t zfail, uint32_t zpass)
{ cellGcmSetStencilOp(gCellGcmCurrentContext, fail, zfail, zpass); }

static inline void cellGcmSetStencilMask(uint32_t mask)
{ cellGcmSetStencilMask(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetBackStencilFunc(uint32_t func, int32_t ref, uint32_t mask)
{ cellGcmSetBackStencilFunc(gCellGcmCurrentContext, func, ref, mask); }

static inline void cellGcmSetBackStencilOp(uint32_t fail, uint32_t zfail, uint32_t zpass)
{ cellGcmSetBackStencilOp(gCellGcmCurrentContext, fail, zfail, zpass); }

static inline void cellGcmSetBackStencilMask(uint32_t mask)
{ cellGcmSetBackStencilMask(gCellGcmCurrentContext, mask); }

static inline void cellGcmSetAlphaTestEnable(uint32_t enable)
{ cellGcmSetAlphaTestEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetFrequencyDividerOperation(uint16_t op)
{ cellGcmSetFrequencyDividerOperation(gCellGcmCurrentContext, op); }

static inline void cellGcmSetUpdateFragmentProgramParameter(uint32_t offset)
{ cellGcmSetUpdateFragmentProgramParameter(gCellGcmCurrentContext, offset); }

static inline void cellGcmSetUpdateFragmentProgramParameterLocation(uint32_t offset, uint32_t location)
{ cellGcmSetUpdateFragmentProgramParameterLocation(gCellGcmCurrentContext, offset, location); }

/* The no-context cellGcmSetFragmentProgramControl(prog, controlTxp,
 * reserved0, reserved1) overload lives in <cell/gcm/gcm_cg_bridge.h>
 * with the rest of the Cg-program-handle fragment-program surface. */

static inline void cellGcmSetInvalidateZcull(void)
{ cellGcmSetInvalidateZcull(gCellGcmCurrentContext); }

static inline void cellGcmSetZcullEnable(uint32_t depth, uint32_t stencil)
{ cellGcmSetZcullEnable(gCellGcmCurrentContext, depth, stencil); }

static inline void cellGcmSetZMinMaxControl(uint32_t cullNearFarEnable,
                                            uint32_t zclampEnable,
                                            uint32_t cullIgnoreW)
{ cellGcmSetZMinMaxControl(gCellGcmCurrentContext, cullNearFarEnable, zclampEnable, cullIgnoreW); }

static inline void cellGcmSetRenderEnable(uint32_t enable, uint32_t offset)
{ cellGcmSetRenderEnable(gCellGcmCurrentContext, enable, offset); }

static inline void cellGcmSetZpassPixelCountEnable(uint32_t enable)
{ cellGcmSetZpassPixelCountEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetReport(uint8_t type, uint32_t index)
{ cellGcmSetReport(gCellGcmCurrentContext, type, index); }

static inline void cellGcmSetClearReport(uint8_t type)
{ cellGcmSetClearReport(gCellGcmCurrentContext, type); }

static inline void cellGcmSetReportLocation(uint32_t location)
{ cellGcmSetReportLocation(gCellGcmCurrentContext, location); }

static inline void cellGcmInlineTransfer(uint32_t dstOffset, const void *srcAdr,
                                         uint32_t sizeInWords,
                                         uint8_t location = CELL_GCM_LOCATION_LOCAL)
{ cellGcmInlineTransfer(gCellGcmCurrentContext, dstOffset, srcAdr, sizeInWords, location); }

static inline void cellGcmSetAlphaFunc(uint32_t func, uint32_t ref)
{ cellGcmSetAlphaFunc(gCellGcmCurrentContext, func, ref); }

static inline void cellGcmSetBlendEnableMrt(uint32_t mrt1, uint32_t mrt2, uint32_t mrt3)
{ cellGcmSetBlendEnableMrt(gCellGcmCurrentContext, mrt1, mrt2, mrt3); }

static inline void cellGcmSetBlendOptimization(uint32_t enable)
{ cellGcmSetBlendOptimization(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetConvertSwizzleFormat(uint32_t dstOffset, uint32_t dstWidth,
                                                  uint32_t dstHeight, uint32_t dstX, uint32_t dstY,
                                                  uint32_t srcOffset, uint32_t srcPitch,
                                                  uint32_t srcX, uint32_t srcY, uint32_t width,
                                                  uint32_t height, uint32_t bytesPerPixel,
                                                  uint32_t mode)
{ cellGcmSetConvertSwizzleFormat(gCellGcmCurrentContext, dstOffset, dstWidth, dstHeight, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel, mode); }

static inline void cellGcmSetCylindricalWrap(uint32_t enable, uint32_t reserved)
{ cellGcmSetCylindricalWrap(gCellGcmCurrentContext, enable, reserved); }

static inline void cellGcmSetDepthFormat(uint32_t format)
{ cellGcmSetDepthFormat(gCellGcmCurrentContext, format); }

static inline void cellGcmSetFragmentProgramOffset(CGprogram prog, uint32_t offset,
                                                   uint32_t location)
{ cellGcmSetFragmentProgramOffset(gCellGcmCurrentContext, prog, offset, location); }

static inline void cellGcmSetFragmentProgramParameterPointer(CGprogram prog, CGparameter param,
                                                             uint32_t offset, uint32_t srcOffset)
{ cellGcmSetFragmentProgramParameterPointer(gCellGcmCurrentContext, prog, param, offset, srcOffset); }

static inline void cellGcmSetInlineTransfer(uint32_t dstOffset, const void *srcAdr,
                                            uint32_t sizeInWords)
{ cellGcmSetInlineTransfer(gCellGcmCurrentContext, dstOffset, srcAdr, sizeInWords); }

static inline void cellGcmSetInlineTransferAlignedPointer(uint32_t offset, uint32_t count,
                                                          void **pointer)
{ cellGcmSetInlineTransferAlignedPointer(gCellGcmCurrentContext, offset, count, pointer); }

static inline void cellGcmSetInlineTransferPointer(uint32_t offset, uint32_t count, void **pointer)
{ cellGcmSetInlineTransferPointer(gCellGcmCurrentContext, offset, count, pointer); }

static inline void cellGcmSetNoParanoidTextureFetches(uint16_t samplerMask)
{ cellGcmSetNoParanoidTextureFetches(gCellGcmCurrentContext, samplerMask); }

static inline void cellGcmSetPointSize(float size)
{ cellGcmSetPointSize(gCellGcmCurrentContext, size); }

static inline void cellGcmSetPointSpriteControl(uint32_t enable, uint32_t rMode, uint32_t texCoords)
{ cellGcmSetPointSpriteControl(gCellGcmCurrentContext, enable, rMode, texCoords); }

static inline void cellGcmSetPolygonOffset(float factor, float units)
{ cellGcmSetPolygonOffset(gCellGcmCurrentContext, factor, units); }

static inline void cellGcmSetPolygonOffsetFillEnable(uint32_t enable)
{ cellGcmSetPolygonOffsetFillEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetPolygonOffsetLineEnable(uint32_t enable)
{ cellGcmSetPolygonOffsetLineEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetPolygonStippleEnable(uint32_t enable)
{ cellGcmSetPolygonStippleEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetPolygonStipplePattern(const uint32_t pattern[32])
{ cellGcmSetPolygonStipplePattern(gCellGcmCurrentContext, pattern); }

static inline void cellGcmSetRestartIndex(uint32_t index)
{ cellGcmSetRestartIndex(gCellGcmCurrentContext, index); }

static inline void cellGcmSetRestartIndexEnable(uint32_t enable)
{ cellGcmSetRestartIndexEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetScullControl(uint16_t func, uint8_t ref, uint8_t mask)
{ cellGcmSetScullControl(gCellGcmCurrentContext, func, ref, mask); }

static inline void cellGcmSetSkipNop(uint32_t count)
{ cellGcmSetSkipNop(gCellGcmCurrentContext, count); }

static inline void cellGcmSetTransferLocation(uint32_t location)
{ cellGcmSetTransferLocation(gCellGcmCurrentContext, location); }

static inline void cellGcmSetTransformBranchBits(uint32_t branchBits)
{ cellGcmSetTransformBranchBits(gCellGcmCurrentContext, branchBits); }

static inline void cellGcmSetTwoSideLightEnable(uint32_t enable)
{ cellGcmSetTwoSideLightEnable(gCellGcmCurrentContext, enable); }

static inline void cellGcmSetUserCommand(uint32_t cause)
{ cellGcmSetUserCommand(gCellGcmCurrentContext, cause); }

static inline void cellGcmSetVertexData1f(uint8_t index, float v)
{ cellGcmSetVertexData1f(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexData2f(uint8_t index, const float v[2])
{ cellGcmSetVertexData2f(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexData2s(uint8_t index, const int16_t v[2])
{ cellGcmSetVertexData2s(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexData3f(uint8_t index, const float v[3])
{ cellGcmSetVertexData3f(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexData4s(uint8_t index, const int16_t v[4])
{ cellGcmSetVertexData4s(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexData4ub(uint8_t index, const uint8_t v[4])
{ cellGcmSetVertexData4ub(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexDataArrayFormat(uint8_t index, uint16_t frequency,
                                                   uint8_t stride, uint8_t size, uint8_t type)
{ cellGcmSetVertexDataArrayFormat(gCellGcmCurrentContext, index, frequency, stride, size, type); }

static inline void cellGcmSetVertexDataArrayOffset(uint8_t index, uint8_t location, uint32_t offset)
{ cellGcmSetVertexDataArrayOffset(gCellGcmCurrentContext, index, location, offset); }

static inline void cellGcmSetVertexDataBase(uint32_t baseOffset, uint32_t baseIndex)
{ cellGcmSetVertexDataBase(gCellGcmCurrentContext, baseOffset, baseIndex); }

static inline void cellGcmSetVertexDataScaled4s(uint8_t index, const int16_t v[4])
{ cellGcmSetVertexDataScaled4s(gCellGcmCurrentContext, index, v); }

static inline void cellGcmSetVertexProgramConstantsAlignedPointer(uint32_t start, uint32_t count,
                                                                  void **pointer)
{ cellGcmSetVertexProgramConstantsAlignedPointer(gCellGcmCurrentContext, start, count, pointer); }

static inline void cellGcmSetVertexProgramConstantsPointer(uint32_t start, uint32_t count,
                                                           void **pointer)
{ cellGcmSetVertexProgramConstantsPointer(gCellGcmCurrentContext, start, count, pointer); }

static inline void cellGcmSetVertexProgramParameterBlockAlignedPointer(uint32_t baseConst,
                                                                       uint32_t constCount,
                                                                       void **pointer)
{ cellGcmSetVertexProgramParameterBlockAlignedPointer(gCellGcmCurrentContext, baseConst, constCount, pointer); }

static inline void cellGcmSetVertexProgramParameterBlockPointer(uint32_t baseConst,
                                                                uint32_t constCount, void **pointer)
{ cellGcmSetVertexProgramParameterBlockPointer(gCellGcmCurrentContext, baseConst, constCount, pointer); }

static inline void cellGcmSetVertexProgramRegisterCount(uint32_t registerCount)
{ cellGcmSetVertexProgramRegisterCount(gCellGcmCurrentContext, registerCount); }

static inline void cellGcmSetVertexProgramStartSlot(uint32_t slot)
{ cellGcmSetVertexProgramStartSlot(gCellGcmCurrentContext, slot); }

static inline void cellGcmSetWaitForIdle(void)
{ cellGcmSetWaitForIdle(gCellGcmCurrentContext); }

static inline void cellGcmSetWriteBackEndLabelForConditional(uint8_t index, uint32_t value)
{ cellGcmSetWriteBackEndLabelForConditional(gCellGcmCurrentContext, index, value); }

static inline void cellGcmSetWriteTextureLabelForConditional(uint8_t index, uint32_t value)
{ cellGcmSetWriteTextureLabelForConditional(gCellGcmCurrentContext, index, value); }

static inline void cellGcmSetZcullControl(uint8_t cullDir, uint8_t cullFmt)
{ cellGcmSetZcullControl(gCellGcmCurrentContext, cullDir, cullFmt); }

static inline void cellGcmTransferData(uint32_t dst, uint32_t dstPitch, uint32_t src,
                                       uint32_t srcPitch, uint32_t bytesPerRow, uint32_t rowCount)
{ cellGcmTransferData(gCellGcmCurrentContext, dst, dstPitch, src, srcPitch, bytesPerRow, rowCount); }

/* A context callback takes a CellGcmContextData, which in C++ is derived from
 * the type in CellGcmContextCallback and adds nothing to it.  These accept the
 * program's function as it is written; templates, so that NULL still means the
 * plain form.  They take that one type only: in another derived type the
 * context can be at an offset, which the cast would not apply. */
extern "C++" {
template <class Context> struct __cellGcmContextCallbackResult;
template <> struct __cellGcmContextCallbackResult<CellGcmContextData> { typedef void type; };

template <class Context>
static inline typename __cellGcmContextCallbackResult<Context>::type
cellGcmSetupContextData(CellGcmContextData *context, const uint32_t *addr,
                        uint32_t size, int32_t (*callback)(Context *, uint32_t))
{ cellGcmSetupContextData(context, addr, size, reinterpret_cast<CellGcmContextCallback>(callback)); }

template <class Context>
static inline typename __cellGcmContextCallbackResult<Context>::type
cellGcmSetUserCallback(int32_t (*callback)(Context *, uint32_t))
{ cellGcmSetUserCallback(reinterpret_cast<CellGcmContextCallback>(callback)); }
}

#endif  /* __cplusplus */

#endif  /* PS3TC_CELL_GCM_CMD_OVERLOADS_H */
