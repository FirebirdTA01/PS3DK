/* sdhd3.c -- HD3 sound-bank header parser for libsnd3.
 *
 * Parses big-endian HD3 blocks ('P3HD', 'P3PG', 'P3TN', 'P3VA') using
 * endian-independent byte loads so header validation works on both big-endian
 * PPU and little-endian hosts.
 */
#include <stddef.h>
#include <stdint.h>
#include <cell/snd3.h>

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24)
         | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)
         |  (uint32_t)p[3];
}

static int check_common(const uint8_t *base)
{
    if (!base)
        return 0;
    return read_be32(base) == CELL_HD3_ID_COMMON_U32;
}

int32_t _cellSnd3Sdhd3GetVersion(const void *hd3, uint32_t *version)
{
    const uint8_t *base = (const uint8_t *)hd3;

    if (!base || !version)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base))
        return CELL_SND3_ERROR_FORMAT;
    *version = read_be32(base + 8);
    return CELL_OK;
}

int32_t _cellSnd3Sdhd3GetProgramParam(const void *hd3, uint32_t programNumber,
                                      const CellHd3ProgramParamCtx **out)
{
    const uint8_t *base = (const uint8_t *)hd3;
    const uint8_t *pg;
    uint32_t pg_off, entry_off;

    if (!base || !out || programNumber >= CELL_HD3_MAX_PROGRAMS)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base))
        return CELL_SND3_ERROR_FORMAT;

    pg_off = read_be32(base + 16); /* attr_offset[0] */
    if (pg_off == 0 || pg_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    pg = base + pg_off;
    if (read_be32(pg) != CELL_HD3_ID_PROGRAM_U32)
        return CELL_SND3_ERROR_FORMAT;

    entry_off = read_be32(pg + 32 + programNumber * 4u);
    if (entry_off == 0 || entry_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    *out = (const CellHd3ProgramParamCtx *)(base + entry_off);
    return CELL_OK;
}

int32_t _cellSnd3Sdhd3GetToneParam(const void *hd3, uint32_t toneIndex,
                                   const CellHd3ToneParamCtx **out)
{
    const uint8_t *base = (const uint8_t *)hd3;
    const uint8_t *tn;
    const uint8_t *elem;
    uint32_t tn_off, stride, low, high;

    if (!base || !out)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base))
        return CELL_SND3_ERROR_FORMAT;

    tn_off = read_be32(base + 20); /* attr_offset[1] */
    if (tn_off == 0 || tn_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    tn = base + tn_off;
    if (read_be32(tn) != CELL_HD3_ID_TONE_U32)
        return CELL_SND3_ERROR_FORMAT;

    stride = read_be32(tn + 8);
    low    = read_be32(tn + 16);
    high   = read_be32(tn + 20);
    if (stride < sizeof(CellHd3ToneParamCtx) || low > high
        || toneIndex < low || toneIndex > high)
        return CELL_SND3_ERROR_FORMAT;

    elem = tn + 32u + (toneIndex - low) * stride;
    /* Note: vagParamCtxIndex == 0xffffffff is valid (TONE_NOISE).  An unused
     * slot is padded with 0xffffffff across all fields (including priority,
     * group, note_low). */
    if (read_be32(elem + 4) == CELL_HD3_UNUSED_INDEX
        && read_be32(elem + 8) == CELL_HD3_UNUSED_INDEX
        && read_be32(elem + 16) == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    *out = (const CellHd3ToneParamCtx *)elem;
    return CELL_OK;
}

int32_t _cellSnd3Sdhd3GetVagParam(const void *hd3, uint32_t vagIndex,
                                  const CellHd3VagParamCtx **out)
{
    const uint8_t *base = (const uint8_t *)hd3;
    const uint8_t *va;
    const uint8_t *elem;
    uint32_t va_off, stride, low, high;

    if (!base || !out)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base))
        return CELL_SND3_ERROR_FORMAT;

    va_off = read_be32(base + 24); /* attr_offset[2] */
    if (va_off == 0 || va_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    va = base + va_off;
    if (read_be32(va) != CELL_HD3_ID_VAG_U32)
        return CELL_SND3_ERROR_FORMAT;

    stride = read_be32(va + 8);
    low    = read_be32(va + 16);
    high   = read_be32(va + 20);
    if (stride < sizeof(CellHd3VagParamCtx) || low > high
        || vagIndex < low || vagIndex > high)
        return CELL_SND3_ERROR_FORMAT;

    elem = va + 32u + (vagIndex - low) * stride;
    if (read_be32(elem) == CELL_HD3_UNUSED_INDEX
        && read_be32(elem + 4) == CELL_HD3_UNUSED_INDEX
        && read_be32(elem + 8) == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    *out = (const CellHd3VagParamCtx *)elem;
    return CELL_OK;
}
