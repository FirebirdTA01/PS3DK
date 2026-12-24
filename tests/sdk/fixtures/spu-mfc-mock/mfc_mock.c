/* Simulated MFC for host tests; see mfc_mock.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mfc_mock.h"
#include "spu_mfcio.h"

uint8_t mfc_mock_memory[MFC_MOCK_MEMORY] __attribute__((aligned(128)));
int mfc_mock_swap32;
void (*mfc_mock_on_reserve)(uint64_t line_ea);
unsigned long mfc_mock_reserves;
int (*mfc_mock_on_putllc)(uint64_t line_ea);
unsigned long mfc_mock_putllc_attempts;
unsigned long mfc_mock_putllc_lost;
uint32_t mfc_mock_tag_mask;
uint32_t mfc_mock_unwaited;
uint32_t mfc_mock_caller_tags;

int mfc_mock_lose_alternate(uint64_t line_ea)
{
    (void)line_ea;
    return (mfc_mock_putllc_attempts & 1) != 0;
}

static uint64_t reserved_line = UINT64_MAX;
static uint32_t atomic_status;

static void die(const char *what, uint64_t ea, uint32_t size)
{
    printf("FAIL: illegal MFC command: %s (ea 0x%llx, size %u)\n", what,
           (unsigned long long)ea, size);
    exit(3);
}

void mfc_mock_mailbox(int channel, uint32_t value)
{
    printf("FAIL: mailbox channel %d written (%08x)\n", channel, value);
    exit(3);
}

static void copy(void *dst, const void *src, uint32_t size)
{
    uint32_t i;

    if (!mfc_mock_swap32) {
        memcpy(dst, src, size);
        return;
    }
    for (i = 0; i < size; i += 4) {
        const uint8_t *s = (const uint8_t *)src + i;
        uint8_t *d = (uint8_t *)dst + i;

        d[0] = s[3]; d[1] = s[2]; d[2] = s[1]; d[3] = s[0];
    }
}

/* Any store into the reserved line breaks the reservation. */
static void stored(uint64_t ea, uint32_t size)
{
    if (reserved_line != UINT64_MAX && ea < reserved_line + 128
        && ea + size > reserved_line)
        reserved_line = UINT64_MAX;
}

/* Transfers no wait has covered yet, in the order they were issued. */
static struct transfer {
    void *local;
    uint64_t ea;
    uint32_t size, tag, cmd;
    uint8_t *data;              /* the source as it was when issued */
} *pending;
static unsigned n_pending, max_pending;

static void issue(void *local, uint64_t ea, uint32_t size, uint32_t tag, uint32_t cmd)
{
    struct transfer *t;
    const uintptr_t at = (uintptr_t)local;
    unsigned i;

    /* Two puts may share a buffer; a get may not share one with anything. */
    for (i = 0; i < n_pending; ++i) {
        const uintptr_t other = (uintptr_t)pending[i].local;

        if (at < other + pending[i].size && other < at + size
            && (cmd == MFC_GET_CMD || pending[i].cmd == MFC_GET_CMD))
            die("a buffer is used again before the wait for its transfer", ea, size);
    }
    /* The hardware queue holds 16 commands, but a full queue only stalls the
     * SPU: any number of transfers may be issued before one wait. */
    if (n_pending == max_pending) {
        max_pending = max_pending ? 2 * max_pending : 64;
        pending = realloc(pending, max_pending * sizeof(*pending));
        if (!pending)
            die("out of host memory", ea, size);
    }
    t = &pending[n_pending];
    *t = (struct transfer){ local, ea, size, tag, cmd, malloc(size) };
    if (!t->data)
        die("out of host memory", ea, size);
    ++n_pending;
    mfc_mock_unwaited |= 1u << tag;
    if (cmd == MFC_GET_CMD) {
        copy(t->data, mfc_mock_memory + ea, size);
        memset(local, 0xee, size);
    } else {
        memcpy(t->data, local, size);
    }
}

uint32_t mfc_mock_tag_wait(void)
{
    unsigned i, kept = 0;

    if (mfc_mock_tag_mask & mfc_mock_caller_tags) {
        printf("FAIL: a wait covers the caller's tags (mask %08x)\n", mfc_mock_tag_mask);
        exit(3);
    }
    for (i = 0; i < n_pending; ++i) {
        struct transfer t = pending[i];

        if (!(mfc_mock_tag_mask & (1u << t.tag))) {
            pending[kept++] = t;
            continue;
        }
        if (t.cmd == MFC_GET_CMD) {
            memcpy(t.local, t.data, t.size);
        } else {
            if (memcmp(t.local, t.data, t.size) != 0)
                die("the buffer of a put changed before its wait", t.ea, t.size);
            copy(mfc_mock_memory + t.ea, t.data, t.size);
            stored(t.ea, t.size);
        }
        free(t.data);
    }
    n_pending = kept;
    mfc_mock_unwaited &= ~mfc_mock_tag_mask;
    return mfc_mock_tag_mask;
}

void mfc_mock_foreign_store(uint64_t ea, const void *bytes, uint32_t size)
{
    memcpy(mfc_mock_memory + ea, bytes, size);
    stored(ea, size);
}

void mfc_mock_command(volatile void *ls, uint64_t ea, uint32_t size,
                      uint32_t tag, uint32_t cmd)
{
    void *local = (void *)(uintptr_t)ls;

    if (ea == 0 || ea + size > MFC_MOCK_MEMORY || ea + size < ea)
        die("out of range", ea, size);
    if (tag > 31)
        die("tag", ea, size);
    if (mfc_mock_swap32 && (size & 3))
        die("swap32 transfer not a word multiple", ea, size);
    switch (cmd) {
    case MFC_GETLLAR_CMD:
    case MFC_PUTLLC_CMD:
    case MFC_PUTLLUC_CMD:
        if ((ea & 127) || ((uintptr_t)local & 127) || size != 128)
            die("line command not on a 128-byte line", ea, size);
        break;
    default:
        if (!(size == 1 || size == 2 || size == 4 || size == 8
              || (size % 16 == 0 && size <= 16384)))
            die("size", ea, size);
        if ((ea & 15) != ((uintptr_t)local & 15) || (size < 16 && (ea & (size - 1))))
            die("alignment", ea, size);
    }

    switch (cmd) {
    case MFC_GET_CMD:
    case MFC_PUT_CMD:
        issue(local, ea, size, tag, cmd);
        break;
    case MFC_GETLLAR_CMD:
        ++mfc_mock_reserves;
        if (mfc_mock_on_reserve)
            mfc_mock_on_reserve(ea);
        copy(local, mfc_mock_memory + ea, 128);
        reserved_line = ea;
        atomic_status = 4;          /* getllar complete */
        break;
    case MFC_PUTLLC_CMD:
        ++mfc_mock_putllc_attempts;
        if (mfc_mock_on_putllc && mfc_mock_on_putllc(ea))
            reserved_line = UINT64_MAX;
        if (reserved_line == ea) {
            copy(mfc_mock_memory + ea, local, 128);
            atomic_status = 0;
        } else {
            atomic_status = MFC_PUTLLC_STATUS;
            ++mfc_mock_putllc_lost;
        }
        reserved_line = UINT64_MAX;
        break;
    case MFC_PUTLLUC_CMD:
        copy(mfc_mock_memory + ea, local, 128);
        stored(ea, 128);
        atomic_status = 2;          /* putlluc complete */
        break;
    default:
        die("command", ea, size);
    }
}

uint32_t mfc_mock_atomic_status(void)
{
    return atomic_status;
}
