/*
 * PS3 Custom Toolchain — sdk/libgcm_cmd/src/gcm_state_link.c
 *
 * Link-time *Unsafe entry points for the line, clip and notify state,
 * the vertex attribute input mask, the vertex data immediates (2f, 3f,
 * 2s, 4s, scaled 4s, 4ub), the vertex data array format and offset, the
 * vertex program start slot and the polygon stipple
 * commands, the inline-array pointer forms, the surface-window and report
 * commands, the performance-monitor trigger and markers, and
 * cellGcmCallbackForSnc,
 * declared in
 * <cell/gcm/gcm_command_link.h>.  Each is a thin wrapper over its unsafe
 * native in <cell/gcm/gcm_state_native.h>, the one writer of those method
 * words; the safe forms are the static inline commands in
 * <cell/gcm/gcm_command_c.h>.
 */

#include <cell/gcm.h>

void cellGcmSetLineWidthUnsafe(CellGcmContextData *context, uint32_t width)
{
    ps3tc_gcm_state_line_width_unsafe(context, width);
}

void cellGcmSetLineStippleEnableUnsafe(CellGcmContextData *context, uint32_t enable)
{
    ps3tc_gcm_state_line_stipple_enable_unsafe(context, enable);
}

void cellGcmSetLineStipplePatternUnsafe(CellGcmContextData *context, const uint16_t *pattern, uint8_t factor)
{
    ps3tc_gcm_state_line_stipple_pattern_unsafe(context, *pattern, factor);
}

void cellGcmSetClipMinMaxUnsafe(CellGcmContextData *context, float min, float max)
{
    ps3tc_gcm_state_clip_min_max_unsafe(context, min, max);
}

void cellGcmSetVertexAttribInputMaskUnsafe(CellGcmContextData *context, uint16_t mask)
{
    ps3tc_gcm_state_vertex_attrib_input_mask_unsafe(context, mask);
}

void cellGcmSetVertexDataArrayFormatUnsafe(CellGcmContextData *context, uint8_t index, uint16_t frequency, uint8_t stride, uint8_t size, uint8_t type)
{
    ps3tc_gcm_state_vertex_data_array_format_unsafe(context, index, frequency, stride, size, type);
}

void cellGcmSetVertexDataArrayOffsetUnsafe(CellGcmContextData *context, uint8_t index, uint8_t location, uint32_t offset)
{
    ps3tc_gcm_state_vertex_data_array_offset_unsafe(context, index, location, offset);
}

void cellGcmSetVertexProgramStartSlotUnsafe(CellGcmContextData *context, uint32_t slot)
{
    ps3tc_gcm_state_vertex_program_start_slot_unsafe(context, slot);
}

void cellGcmSetTransferLocationUnsafe(CellGcmContextData *context, uint32_t location)
{
    ps3tc_gcm_state_transfer_location_unsafe(context, location);
}

void cellGcmSetVertexProgramRegisterCountUnsafe(CellGcmContextData *context, uint32_t registerCount)
{
    ps3tc_gcm_state_vertex_program_register_count_unsafe(context, registerCount);
}

void cellGcmSetVertexDataBaseUnsafe(CellGcmContextData *context, uint32_t baseOffset, uint32_t baseIndex)
{
    ps3tc_gcm_state_vertex_data_base_unsafe(context, baseOffset, baseIndex);
}

void cellGcmSetUserCommandUnsafe(CellGcmContextData *context, uint32_t cause)
{
    ps3tc_gcm_state_user_command_unsafe(context, cause);
}

void cellGcmSetWriteBackEndLabelForConditionalUnsafe(CellGcmContextData *context, uint8_t index, uint32_t value)
{
    ps3tc_gcm_state_write_back_end_label_for_conditional_unsafe(context, index, value);
}

void cellGcmSetWriteTextureLabelForConditionalUnsafe(CellGcmContextData *context, uint8_t index, uint32_t value)
{
    ps3tc_gcm_state_write_texture_label_for_conditional_unsafe(context, index, value);
}

void cellGcmSetVertexData1fUnsafe(CellGcmContextData *context, uint8_t index, float v)
{
    ps3tc_gcm_state_vertex_data_1f_unsafe(context, index, v);
}

void cellGcmSetNoParanoidTextureFetchesUnsafe(CellGcmContextData *context, uint16_t samplerMask)
{
    ps3tc_gcm_state_no_paranoid_texture_fetches_unsafe(context, samplerMask);
}

void cellGcmSetInlineTransferPointerUnsafe(CellGcmContextData *context, uint32_t offset, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_inline_transfer_pointer_unsafe(context, offset, count, pointer);
}

void cellGcmSetInlineTransferAlignedPointerUnsafe(CellGcmContextData *context, uint32_t offset, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_inline_transfer_aligned_pointer_unsafe(context, offset, count, pointer);
}

void cellGcmSetInlineTransferUnsafe(CellGcmContextData *context, uint32_t dstOffset, const void *srcAdr, uint32_t sizeInWords)
{
    ps3tc_gcm_state_set_inline_transfer_unsafe(context, dstOffset, srcAdr, sizeInWords);
}

void cellGcmSetVertexProgramConstantsPointerUnsafe(CellGcmContextData *context, uint32_t start, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_vertex_program_constants_pointer_unsafe(context, start, count, pointer);
}

void cellGcmSetVertexProgramConstantsAlignedPointerUnsafe(CellGcmContextData *context, uint32_t start, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_vertex_program_constants_aligned_pointer_unsafe(context, start, count, pointer);
}

void cellGcmSetVertexProgramParameterBlockPointerUnsafe(CellGcmContextData *context, uint32_t baseConst, uint32_t constCount, void **pointer)
{
    ps3tc_gcm_state_vertex_program_parameter_block_pointer_unsafe(context, baseConst, constCount, pointer);
}

void cellGcmSetVertexProgramParameterBlockAlignedPointerUnsafe(CellGcmContextData *context, uint32_t baseConst, uint32_t constCount, void **pointer)
{
    ps3tc_gcm_state_vertex_program_parameter_block_aligned_pointer_unsafe(context, baseConst, constCount, pointer);
}

void cellGcmSetTextureUnsafe(CellGcmContextData *context, uint8_t index, const CellGcmTexture *texture)
{
    ps3tc_gcm_load_texture_unsafe(context, index, (const gcmTexture *)texture);
}

void cellGcmSetTextureBorderUnsafe(CellGcmContextData *context, uint8_t index, const CellGcmTexture *texture, uint8_t border)
{
    ps3tc_gcm_load_texture_border_unsafe(context, index, (const gcmTexture *)texture, border);
}

void cellGcmSetTextureControlUnsafe(CellGcmContextData *context, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso)
{
    ps3tc_gcm_tex_control_unsafe(context, index, enable, minlod, maxlod, maxaniso);
}

void cellGcmSetTextureControlAlphaKillUnsafe(CellGcmContextData *context, uint8_t index, uint32_t enable, uint16_t minlod, uint16_t maxlod, uint8_t maxaniso, uint8_t alphakill)
{
    ps3tc_gcm_tex_control_alpha_kill_unsafe(context, index, enable, minlod, maxlod, maxaniso, alphakill);
}

void cellGcmSetTextureFilterUnsafe(CellGcmContextData *context, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv)
{
    ps3tc_gcm_tex_filter_unsafe(context, index, bias, min, mag, conv);
}

void cellGcmSetTextureFilterSignedUnsafe(CellGcmContextData *context, uint8_t index, uint16_t bias, uint8_t min, uint8_t mag, uint8_t conv, uint8_t as, uint8_t rs, uint8_t gs, uint8_t bs)
{
    ps3tc_gcm_tex_filter_signed_unsafe(context, index, bias, min, mag, conv, as, rs, gs, bs);
}

void cellGcmSetTextureAddressUnsafe(CellGcmContextData *context, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma)
{
    ps3tc_gcm_tex_wrap_mode_unsafe(context, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma);
}

void cellGcmSetTextureAddressAnisoBiasUnsafe(CellGcmContextData *context, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias)
{
    ps3tc_gcm_tex_wrap_mode_aniso_bias_unsafe(context, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias);
}

void cellGcmSetTextureAddressAnisoBiasRemapUnsafe(CellGcmContextData *context, uint8_t index, uint8_t wraps, uint8_t wrapt, uint8_t wrapr, uint8_t unsignedRemap, uint8_t zfunc, uint8_t gamma, uint8_t anisoBias, uint8_t signedRemap)
{
    ps3tc_gcm_tex_wrap_mode_aniso_bias_remap_unsafe(context, index, wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias, signedRemap);
}

void cellGcmSetTextureOptimizationUnsafe(CellGcmContextData *context, uint8_t index, uint8_t slope, uint8_t iso, uint8_t aniso)
{
    ps3tc_gcm_tex_optimization_unsafe(context, index, slope, iso, aniso);
}

void cellGcmSetTextureRemapUnsafe(CellGcmContextData *context, uint8_t index, uint32_t remap)
{
    ps3tc_gcm_tex_remap_unsafe(context, index, remap);
}

void cellGcmSetVertexTextureUnsafe(CellGcmContextData *context, uint8_t index, const CellGcmTexture *texture)
{
    ps3tc_gcm_vertex_texture_unsafe(context, index, (const gcmTexture *)texture);
}

void cellGcmSetPolygonStippleEnableUnsafe(CellGcmContextData *context, uint32_t enable)
{
    ps3tc_gcm_state_polygon_stipple_enable_unsafe(context, enable);
}

void cellGcmSetPolygonStipplePatternUnsafe(CellGcmContextData *context, const uint32_t pattern[32])
{
    ps3tc_gcm_state_polygon_stipple_pattern_unsafe(context, pattern);
}

void cellGcmSetVertexData2fUnsafe(CellGcmContextData *context, uint8_t index, const float v[2])
{
    ps3tc_gcm_state_vertex_data_2f_unsafe(context, index, v);
}

void cellGcmSetVertexData3fUnsafe(CellGcmContextData *context, uint8_t index, const float v[3])
{
    ps3tc_gcm_state_vertex_data_3f_unsafe(context, index, v);
}

void cellGcmSetVertexData4sUnsafe(CellGcmContextData *context, uint8_t index, const int16_t v[4])
{
    ps3tc_gcm_state_vertex_data_4s_unsafe(context, index, v);
}

void cellGcmSetVertexDataScaled4sUnsafe(CellGcmContextData *context, uint8_t index, const int16_t v[4])
{
    ps3tc_gcm_state_vertex_data_scaled4s_unsafe(context, index, v);
}

void cellGcmSetVertexData2sUnsafe(CellGcmContextData *context, uint8_t index, const int16_t v[2])
{
    ps3tc_gcm_state_vertex_data_2s_unsafe(context, index, v);
}

void cellGcmSetVertexData4ubUnsafe(CellGcmContextData *context, uint8_t index, const uint8_t v[4])
{
    ps3tc_gcm_state_vertex_data_4ub_unsafe(context, index, v);
}

void cellGcmSetNotifyUnsafe(CellGcmContextData *context)
{
    ps3tc_gcm_state_notify_unsafe(context);
}

void cellGcmSetNotifyIndexUnsafe(CellGcmContextData *context, uint32_t index)
{
    ps3tc_gcm_state_notify_index_unsafe(context, index);
}

/* Inline-array pointer forms (see <cell/gcm/gcm_state_native.h>). */
void cellGcmSetDrawInlineArrayPointerUnsafe(CellGcmContextData *context, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_draw_inline_array_pointer_unsafe(context, count, pointer);
}

void cellGcmSetDrawInlineIndexArray32PointerUnsafe(CellGcmContextData *context, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_draw_inline_index_array32_pointer_unsafe(context, count, pointer);
}

void cellGcmSetDrawInlineIndexArray16PointerUnsafe(CellGcmContextData *context, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_draw_inline_index_array16_pointer_unsafe(context, count, pointer);
}

void cellGcmSetDrawInlineArrayAlignedPointerUnsafe(CellGcmContextData *context, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_draw_inline_array_aligned_pointer_unsafe(context, count, pointer);
}

void cellGcmSetDrawInlineIndexArray32AlignedPointerUnsafe(CellGcmContextData *context, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_draw_inline_index_array32_aligned_pointer_unsafe(context, count, pointer);
}

void cellGcmSetDrawInlineIndexArray16AlignedPointerUnsafe(CellGcmContextData *context, uint32_t count, void **pointer)
{
    ps3tc_gcm_state_draw_inline_index_array16_aligned_pointer_unsafe(context, count, pointer);
}

/* Surface window and report commands. */
void cellGcmSetSurfaceWindowUnsafe(CellGcmContextData *context, const CellGcmSurface *surface,
                                   uint32_t origin, uint32_t pixelCenter)
{
    ps3tc_gcm_state_surface_window_unsafe(context, surface, origin, pixelCenter);
}

void cellGcmSetTransferReportDataUnsafe(CellGcmContextData *context, uint32_t offset, uint32_t index, uint32_t count)
{
    ps3tc_gcm_state_transfer_report_data_unsafe(context, offset, index, count);
}

void cellGcmSetReportLocationUnsafe(CellGcmContextData *context, uint32_t location)
{
    ps3tc_gcm_state_report_location_unsafe(context, location);
}

void cellGcmSetTimeStampUnsafe(CellGcmContextData *context, uint32_t index)
{
    /* Report the write to the profiler's resource-conflict check, as the
     * safe form and the other report writers do (nothing outside
     * PS3TC_PROF_AUTO builds; the Makefile builds this file again for the
     * profiled archive). */
    PS3TC_GCM_REPORT_OBSERVED(context, index);
    ps3tc_gcm_state_time_stamp_unsafe(context, index);
}

void cellGcmSetPerfMonTriggerUnsafe(CellGcmContextData *context)
{
    ps3tc_gcm_state_perf_mon_trigger_unsafe(context);
}

/* An ordinary (non-inline) call to the context callback, so the caller's
 * code needs no call through a function pointer of its own. */
int32_t cellGcmCallbackForSnc(CellGcmContextData *context, uint32_t count)
{
    if (!context || !context->callback)
        return (int32_t)CELL_GCM_ERROR_FAILURE;
#ifdef __SPU__
    return context->callback(context, count);   /* native SPU function pointer */
#else
    return ps3tc_gcm_invoke_callback(context, count);
#endif
}

void cellGcmSetPerfMonMarkerUnsafe(CellGcmContextData *context, const char *szString)
{
    ps3tc_gcm_state_perf_mon_marker_unsafe(context, szString);
}

void cellGcmSetPerfMonPushMarkerUnsafe(CellGcmContextData *context, const char *szString)
{
    ps3tc_gcm_state_perf_mon_push_marker_unsafe(context, szString);
}

void cellGcmSetPerfMonPopMarkerUnsafe(CellGcmContextData *context)
{
    ps3tc_gcm_state_perf_mon_pop_marker_unsafe(context);
}

void cellGcmTransferDataUnsafe(CellGcmContextData *context, uint32_t dst, uint32_t dstPitch, uint32_t src, uint32_t srcPitch,
                               uint32_t bytesPerRow, uint32_t rowCount)
{
    ps3tc_gcm_state_transfer_data_chunks_unsafe(context, dst, (int32_t)dstPitch, src, (int32_t)srcPitch, bytesPerRow, rowCount);
}
