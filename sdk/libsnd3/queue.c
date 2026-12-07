/* queue.c -- double-buffered command request queue for libsnd3.
 *
 * Commands are appended into the active write buffer as 4-byte-aligned
 * {uint32_t cmd_id, uint32_t payload_size, uint8_t payload[]} records.
 * _cellSnd3QueChangeActiveQue() swaps the write buffer into the read slot
 * and resets the new write buffer for the next granularity period.
 */
#include <stddef.h>
#include <stdint.h>
#include <cell/snd3.h>

typedef struct Snd3QueHeader {
    uint32_t cmd_id;
    uint32_t payload_size;
} Snd3QueHeader;

typedef struct Snd3QueState {
    int       bound;
    uint8_t  *buf[2];
    uint32_t  cap[2];
    uint32_t  write_idx;
    uint32_t  write_pos;
    uint32_t  write_count;
    uint32_t  read_pos;
    uint32_t  read_len;
    uint32_t  read_count;
} Snd3QueState;

static Snd3QueState g_que;

static uint32_t align4(uint32_t n)
{
    return (n + 3u) & ~3u;
}

int32_t _cellSnd3QueBindRequestQue(const CellSnd3RequestQueueCtx *queue)
{
    if (!queue || !queue->frontQueue || !queue->rearQueue
        || queue->frontQueueSize < sizeof(Snd3QueHeader)
        || queue->rearQueueSize < sizeof(Snd3QueHeader))
        return CELL_SND3_ERROR_PARAM;
    if (g_que.bound)
        return CELL_SND3_ERROR_ALREADY;

    g_que.buf[0]      = (uint8_t *)queue->frontQueue;
    g_que.cap[0]      = queue->frontQueueSize;
    g_que.buf[1]      = (uint8_t *)queue->rearQueue;
    g_que.cap[1]      = queue->rearQueueSize;
    g_que.write_idx   = 0;
    g_que.write_pos   = 0;
    g_que.write_count = 0;
    g_que.read_pos    = 0;
    g_que.read_len    = 0;
    g_que.read_count  = 0;
    g_que.bound       = 1;
    return CELL_OK;
}

int32_t _cellSnd3QueUnbindRequestQue(void)
{
    if (!g_que.bound)
        return CELL_SND3_ERROR_NOTINIT;

    g_que.bound       = 0;
    g_que.buf[0]      = NULL;
    g_que.buf[1]      = NULL;
    g_que.cap[0]      = 0;
    g_que.cap[1]      = 0;
    g_que.write_idx   = 0;
    g_que.write_pos   = 0;
    g_que.write_count = 0;
    g_que.read_pos    = 0;
    g_que.read_len    = 0;
    g_que.read_count  = 0;
    return CELL_OK;
}

int32_t _cellSnd3QueChangeActiveQue(void)
{
    if (!g_que.bound)
        return CELL_SND3_ERROR_NOTINIT;

    /* Previous write buffer becomes the active read buffer. */
    g_que.read_pos    = 0;
    g_que.read_len    = g_que.write_pos;
    g_que.read_count  = g_que.write_count;
    g_que.write_idx  ^= 1u;
    g_que.write_pos   = 0;
    g_que.write_count = 0;
    return CELL_OK;
}

int32_t _cellSnd3QueAddQue(uint32_t cmd_id, const void *payload,
                           uint32_t payload_size)
{
    Snd3QueHeader hdr;
    uint32_t wi, rem, max_payload, padded, need;
    uint8_t *dst;

    if (!g_que.bound)
        return CELL_SND3_ERROR_NOTINIT;
    if (payload_size > 0 && !payload)
        return CELL_SND3_ERROR_PARAM;

    wi = g_que.write_idx;
    if (g_que.write_pos > g_que.cap[wi])
        return CELL_SND3_ERROR_REQUESTQUEFULL;
    rem = g_que.cap[wi] - g_que.write_pos;
    if (rem < (uint32_t)sizeof(Snd3QueHeader))
        return CELL_SND3_ERROR_REQUESTQUEFULL;

    max_payload = rem - (uint32_t)sizeof(Snd3QueHeader);
    if (payload_size > max_payload || payload_size > UINT32_MAX - 3u)
        return CELL_SND3_ERROR_REQUESTQUEFULL;

    padded = align4(payload_size);
    if (padded > max_payload)
        return CELL_SND3_ERROR_REQUESTQUEFULL;
    need = (uint32_t)sizeof(Snd3QueHeader) + padded;

    hdr.cmd_id       = cmd_id;
    hdr.payload_size = payload_size;
    dst = g_que.buf[wi] + g_que.write_pos;
    _cellSnd3Memcpy(dst, &hdr, sizeof(hdr));
    if (payload_size > 0)
        _cellSnd3Memcpy(dst + sizeof(hdr), payload, payload_size);

    g_que.write_pos += need;
    g_que.write_count += 1u;
    return CELL_OK;
}

int32_t _cellSnd3QueReadQue(uint32_t *cmd_id, void *payload_buf,
                            uint32_t buf_size, uint32_t *out_size)
{
    Snd3QueHeader hdr;
    uint32_t ri, rem, max_payload, padded, record_bytes;
    const uint8_t *src;

    if (!g_que.bound)
        return CELL_SND3_ERROR_NOTINIT;
    if (!cmd_id)
        return CELL_SND3_ERROR_PARAM;
    if (g_que.read_count == 0
        || g_que.read_pos > g_que.read_len
        || g_que.read_len - g_que.read_pos < (uint32_t)sizeof(hdr))
        return 1; /* empty */

    rem         = g_que.read_len - g_que.read_pos;
    max_payload = rem - (uint32_t)sizeof(hdr);

    ri  = g_que.write_idx ^ 1u;
    src = g_que.buf[ri] + g_que.read_pos;
    _cellSnd3Memcpy(&hdr, src, sizeof(hdr));

    /* Validate raw payload_size against remaining bytes before any rounding
     * or addition so malformed values (e.g. 0xfffffff8..0xffffffff) cannot
     * wrap sizeof(hdr) + align4(payload_size) back into range. */
    if (hdr.payload_size > max_payload || hdr.payload_size > UINT32_MAX - 3u) {
        g_que.read_pos   = g_que.read_len;
        g_que.read_count = 0;
        return CELL_SND3_ERROR_FORMAT;
    }
    padded = align4(hdr.payload_size);
    if (padded > max_payload) {
        g_que.read_pos   = g_que.read_len;
        g_que.read_count = 0;
        return CELL_SND3_ERROR_FORMAT;
    }
    record_bytes = (uint32_t)sizeof(hdr) + padded;

    if (hdr.payload_size > 0) {
        if (!payload_buf || buf_size < hdr.payload_size)
            return CELL_SND3_ERROR_PARAM;
        _cellSnd3Memcpy(payload_buf, src + sizeof(hdr), hdr.payload_size);
    }

    *cmd_id = hdr.cmd_id;
    if (out_size)
        *out_size = hdr.payload_size;
    g_que.read_pos   += record_bytes;
    g_que.read_count -= 1u;
    return CELL_OK;
}

uint32_t _cellSnd3QueCheckQue(void)
{
    if (!g_que.bound)
        return 0u;
    return g_que.read_count;
}
