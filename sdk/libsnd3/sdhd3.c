/* sdhd3.c -- HD3 sound-bank header parser for libsnd3.
 *
 * Parses big-endian HD3 blocks ('P3HD', 'P3PG', 'P3TN', 'P3VA') using
 * endian-independent byte loads and overflow-safe 64-bit bounds checks
 * against both the enclosing attribute block (8 + attrSize) and the
 * caller-supplied buffer length `hd3_size`.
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

static int in_bounds(uint64_t off, uint64_t len, uint64_t total)
{
    return off <= total && len <= total - off;
}

static int check_common(const uint8_t *base, size_t hd3_size)
{
    uint64_t total = (uint64_t)hd3_size;
    uint64_t block;

    if (!base || total < (uint64_t)sizeof(CellHd3CommonAttr))
        return 0;
    if (read_be32(base) != CELL_HD3_ID_COMMON_U32)
        return 0;

    block = 8ull + (uint64_t)read_be32(base + 4);
    if (block < (uint64_t)sizeof(CellHd3CommonAttr) || block > total)
        return 0;

    return 1;
}

int32_t _cellSnd3Sdhd3GetVersion(const void *hd3, size_t hd3_size,
                                 uint32_t *version)
{
    const uint8_t *base = (const uint8_t *)hd3;

    if (!base || !version)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base, hd3_size))
        return CELL_SND3_ERROR_FORMAT;
    *version = read_be32(base + 8);
    return CELL_OK;
}

int32_t _cellSnd3Sdhd3GetProgramParam(const void *hd3, size_t hd3_size,
                                      uint32_t programNumber,
                                      const CellHd3ProgramParamCtx **out)
{
    const uint8_t *base = (const uint8_t *)hd3;
    const uint8_t *pg;
    uint64_t total = (uint64_t)hd3_size;
    uint64_t pg_block, pg_payload_start, pg_end, rec_bytes;
    uint32_t pg_off, entry_off, tone_count;

    if (!base || !out || programNumber >= CELL_HD3_MAX_PROGRAMS)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base, hd3_size))
        return CELL_SND3_ERROR_FORMAT;

    pg_off = read_be32(base + 16); /* attr_offset[0] */
    if (pg_off < (uint32_t)sizeof(CellHd3CommonAttr)
        || pg_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;
    if (!in_bounds((uint64_t)pg_off, (uint64_t)sizeof(CellHd3ProgramAttrHeader),
                   total))
        return CELL_SND3_ERROR_FORMAT;

    pg = base + pg_off;
    if (read_be32(pg) != CELL_HD3_ID_PROGRAM_U32)
        return CELL_SND3_ERROR_FORMAT;

    pg_block = 8ull + (uint64_t)read_be32(pg + 4);
    if (pg_block < (uint64_t)sizeof(CellHd3ProgramAttrHeader)
        || !in_bounds((uint64_t)pg_off, pg_block, total))
        return CELL_SND3_ERROR_FORMAT;

    pg_payload_start = (uint64_t)pg_off + (uint64_t)sizeof(CellHd3ProgramAttrHeader);
    pg_end           = (uint64_t)pg_off + pg_block;

    entry_off = read_be32(pg + 32u + programNumber * 4u);
    if (entry_off == 0 || entry_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;
    if ((uint64_t)entry_off < pg_payload_start
        || !in_bounds((uint64_t)entry_off, 16ull, pg_end))
        return CELL_SND3_ERROR_FORMAT;

    tone_count = read_be32(base + entry_off);
    rec_bytes  = 16ull + (uint64_t)tone_count * 4ull;
    if (rec_bytes < (uint64_t)sizeof(CellHd3ProgramParamCtx))
        rec_bytes = (uint64_t)sizeof(CellHd3ProgramParamCtx);
    if (!in_bounds((uint64_t)entry_off, rec_bytes, pg_end))
        return CELL_SND3_ERROR_FORMAT;

    *out = (const CellHd3ProgramParamCtx *)(base + entry_off);
    return CELL_OK;
}

int32_t _cellSnd3Sdhd3GetToneParam(const void *hd3, size_t hd3_size,
                                   uint32_t toneIndex,
                                   const CellHd3ToneParamCtx **out)
{
    const uint8_t *base = (const uint8_t *)hd3;
    const uint8_t *tn;
    const uint8_t *elem;
    uint64_t total = (uint64_t)hd3_size;
    uint64_t tn_block, avail, idx, count, rel;
    uint32_t tn_off, stride, low, high;

    if (!base || !out)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base, hd3_size))
        return CELL_SND3_ERROR_FORMAT;

    tn_off = read_be32(base + 20); /* attr_offset[1] */
    if (tn_off < (uint32_t)sizeof(CellHd3CommonAttr)
        || tn_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;
    if (!in_bounds((uint64_t)tn_off, (uint64_t)sizeof(CellHd3ToneAttrHeader),
                   total))
        return CELL_SND3_ERROR_FORMAT;

    tn = base + tn_off;
    if (read_be32(tn) != CELL_HD3_ID_TONE_U32)
        return CELL_SND3_ERROR_FORMAT;

    tn_block = 8ull + (uint64_t)read_be32(tn + 4);
    if (tn_block < (uint64_t)sizeof(CellHd3ToneAttrHeader)
        || !in_bounds((uint64_t)tn_off, tn_block, total))
        return CELL_SND3_ERROR_FORMAT;

    stride = read_be32(tn + 8);
    low    = read_be32(tn + 16);
    high   = read_be32(tn + 20);
    if (stride < (uint32_t)sizeof(CellHd3ToneParamCtx) || low > high
        || toneIndex < low || toneIndex > high)
        return CELL_SND3_ERROR_FORMAT;

    avail = tn_block - (uint64_t)sizeof(CellHd3ToneAttrHeader);
    count = (uint64_t)(high - low) + 1ull;
    if (count > avail / (uint64_t)stride)
        return CELL_SND3_ERROR_FORMAT;

    idx = (uint64_t)(toneIndex - low);
    rel = (uint64_t)sizeof(CellHd3ToneAttrHeader) + idx * (uint64_t)stride;
    if (!in_bounds(rel, (uint64_t)sizeof(CellHd3ToneParamCtx), tn_block))
        return CELL_SND3_ERROR_FORMAT;

    elem = tn + rel;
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

int32_t _cellSnd3Sdhd3GetVagParam(const void *hd3, size_t hd3_size,
                                  uint32_t vagIndex,
                                  const CellHd3VagParamCtx **out)
{
    const uint8_t *base = (const uint8_t *)hd3;
    const uint8_t *va;
    const uint8_t *elem;
    uint64_t total = (uint64_t)hd3_size;
    uint64_t va_block, avail, idx, count, rel;
    uint32_t va_off, stride, low, high;

    if (!base || !out)
        return CELL_SND3_ERROR_PARAM;
    if (!check_common(base, hd3_size))
        return CELL_SND3_ERROR_FORMAT;

    va_off = read_be32(base + 24); /* attr_offset[2] */
    if (va_off < (uint32_t)sizeof(CellHd3CommonAttr)
        || va_off == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;
    if (!in_bounds((uint64_t)va_off, (uint64_t)sizeof(CellHd3VagAttrHeader),
                   total))
        return CELL_SND3_ERROR_FORMAT;

    va = base + va_off;
    if (read_be32(va) != CELL_HD3_ID_VAG_U32)
        return CELL_SND3_ERROR_FORMAT;

    va_block = 8ull + (uint64_t)read_be32(va + 4);
    if (va_block < (uint64_t)sizeof(CellHd3VagAttrHeader)
        || !in_bounds((uint64_t)va_off, va_block, total))
        return CELL_SND3_ERROR_FORMAT;

    stride = read_be32(va + 8);
    low    = read_be32(va + 16);
    high   = read_be32(va + 20);
    if (stride < (uint32_t)sizeof(CellHd3VagParamCtx) || low > high
        || vagIndex < low || vagIndex > high)
        return CELL_SND3_ERROR_FORMAT;

    avail = va_block - (uint64_t)sizeof(CellHd3VagAttrHeader);
    count = (uint64_t)(high - low) + 1ull;
    if (count > avail / (uint64_t)stride)
        return CELL_SND3_ERROR_FORMAT;

    idx = (uint64_t)(vagIndex - low);
    rel = (uint64_t)sizeof(CellHd3VagAttrHeader) + idx * (uint64_t)stride;
    if (!in_bounds(rel, (uint64_t)sizeof(CellHd3VagParamCtx), va_block))
        return CELL_SND3_ERROR_FORMAT;

    elem = va + rel;
    if (read_be32(elem) == CELL_HD3_UNUSED_INDEX
        && read_be32(elem + 4) == CELL_HD3_UNUSED_INDEX
        && read_be32(elem + 8) == CELL_HD3_UNUSED_INDEX)
        return CELL_SND3_ERROR_FORMAT;

    *out = (const CellHd3VagParamCtx *)elem;
    return CELL_OK;
}
