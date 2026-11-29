/*
 * PS3 Custom Toolchain — sdk/libgcm_cmd/src/gcm_state_link.c
 *
 * Link-time *Unsafe entry points for the line, clip and notify state
 * commands, declared in <cell/gcm/gcm_command_link.h>.  Each is a thin
 * wrapper over its unsafe native in <cell/gcm/gcm_state_native.h>, the one
 * writer of those method words; the safe forms are the static inline
 * commands in <cell/gcm/gcm_command_c.h>.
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

void cellGcmSetNotifyUnsafe(CellGcmContextData *context)
{
    ps3tc_gcm_state_notify_unsafe(context);
}

void cellGcmSetNotifyIndexUnsafe(CellGcmContextData *context, uint32_t index)
{
    ps3tc_gcm_state_notify_index_unsafe(context, index);
}
