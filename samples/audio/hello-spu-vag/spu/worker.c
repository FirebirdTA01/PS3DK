/* worker.c - the SPU program: waits for an order, mixes one block, answers.
 *
 * Each voice has two buffers of 32 VAG blocks in local store.  While one is
 * played the other is filled, by one DMA list that follows the loop: a buffer
 * is always full, and the mixer never sees where the loop ends.
 *
 * A refill needs a list that stays in place until its transfer is over, and a
 * tag to wait for.  There are 14 of both, number n belongs to list n.  When all
 * are taken the next refill waits until any one is done.  With the two tags
 * below, no more than 16 commands are under way: the length of the DMA queue.
 *
 * Orders come through the inbound mailbox: the number of the order, 0 ends the
 * program.
 */
#include <spu_mfcio.h>
#include <stddef.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>

#include "mix.h"
#include "worker.h"

#define BUFFER_BLOCKS  32u
#define REFILLS        14u
#define TAG_ORDER      14u          /* orders and answers */
#define TAG_OUT        15u
#define NONE           0xffu

static uint8_t buffer[MIX_VOICES][2][BUFFER_BLOCKS * VAG_BLOCK_BYTES] __attribute__((aligned(128)));
static mfc_list_element_t list[REFILLS][BUFFER_BLOCKS] __attribute__((aligned(16)));

static struct stream {
    uint64_t blocks;
    uint32_t count, loop_start, looped;
    uint32_t next;                  /* the block that the next refill begins with */
    uint8_t  playing;               /* 0 or 1: the buffer that is played */
    uint8_t  at;                    /* the next block in it */
    uint8_t  filled[2];             /* blocks in each buffer */
    uint8_t  refill[2];             /* the refill that is under way, or NONE */
} stream[MIX_VOICES];

static struct { uint8_t voice, half; } owner[REFILLS];
static uint32_t busy;               /* a bit for each refill under way */

static mix_state  state;
static mix_order  order;
static mix_out    out;
static mix_answer answer;

/* ---- waiting ---------------------------------------------------------- */

static uint32_t wait_all(uint32_t tags)
{
    const uint32_t from = spu_read_decrementer();
    mfc_write_tag_mask(tags);
    const uint32_t done = mfc_read_tag_status_all();
    answer.dma_ticks += from - spu_read_decrementer();
    return done;
}

static uint32_t wait_any(uint32_t tags)
{
    const uint32_t from = spu_read_decrementer();
    mfc_write_tag_mask(tags);
    const uint32_t done = mfc_read_tag_status_any();
    answer.dma_ticks += from - spu_read_decrementer();
    return done;
}

static void refills_done(uint32_t done)
{
    done &= busy;
    busy &= ~done;
    for (uint32_t n = 0; n < REFILLS; n++)
        if (done >> n & 1u)
            stream[owner[n].voice].refill[owner[n].half] = NONE;
}

static void wait_for_half(const struct stream *s, uint32_t half)
{
    if (s->refill[half] != NONE)
        refills_done(wait_all(1u << s->refill[half]));
}

/* ---- the buffers ------------------------------------------------------ */

/* Starts to fill one buffer with the next `want` blocks, or with what is left. */
static void refill(uint32_t voice, uint32_t half, uint32_t want)
{
    struct stream *s = &stream[voice];
    if (busy == (1u << REFILLS) - 1u)
        refills_done(wait_any(busy));
    uint32_t n = 0;
    while (busy >> n & 1u)
        n++;

    uint32_t have = 0, entries = 0;
    while (have < want) {
        if (s->next == s->count) {
            if (!s->looped)
                break;
            s->next = s->loop_start;
        }
        uint32_t run = s->count - s->next;
        if (run > want - have)
            run = want - have;
        list[n][entries++] = (mfc_list_element_t){
            .size = run * VAG_BLOCK_BYTES, .eal = (uint32_t)(s->blocks + s->next * VAG_BLOCK_BYTES) };
        s->next += run;
        have += run;
    }
    s->filled[half] = (uint8_t)have;
    if (have == 0)
        return;
    mfc_getl(buffer[voice][half], s->blocks, list[n], entries * sizeof(list[n][0]), n, 0, 0);
    busy |= 1u << n;
    owner[n].voice = (uint8_t)voice;
    owner[n].half = (uint8_t)half;
    s->refill[half] = (uint8_t)n;
    answer.refills++;
}

static void stream_start(uint32_t voice, const mix_voice_order *o)
{
    struct stream *s = &stream[voice];
    /* What the voice played before may still be on its way into the buffers. */
    wait_for_half(s, 0);
    wait_for_half(s, 1);
    s->blocks = o->blocks;
    s->count = o->count;
    s->loop_start = o->loop_start;
    s->looped = o->looped;
    s->next = 0;
    s->playing = 0;
    s->at = 0;
    /* The first buffer is filled to a different level in voices that follow
     * each other: started together, they do not all refill together. */
    refill(voice, 0, BUFFER_BLOCKS / 4u * (1u + voice % 4u));
    refill(voice, 1, BUFFER_BLOCKS);
}

static const uint8_t *stream_next(uint32_t voice)
{
    struct stream *s = &stream[voice];
    if (s->at == s->filled[s->playing]) {
        const uint32_t used = s->playing;
        s->playing ^= 1u;
        s->at = 0;
        refill(voice, used, BUFFER_BLOCKS);
        if (s->filled[s->playing] == 0)
            return NULL;
    }
    wait_for_half(s, s->playing);
    return buffer[voice][s->playing] + VAG_BLOCK_BYTES * s->at++;
}

/* ---- orders ----------------------------------------------------------- */

int main(uint64_t orders, uint64_t unused2, uint64_t unused3, uint64_t unused4)
{
    /* Not static: the program is position independent, its addresses are known
     * only when it runs. */
    const mix_source source = { stream_start, stream_next };
    (void)unused2; (void)unused3; (void)unused4;
    for (uint32_t v = 0; v < MIX_VOICES; v++)
        stream[v].refill[0] = stream[v].refill[1] = NONE;

    for (;;) {
        const uint32_t number = spu_read_in_mbox();
        if (number == WORKER_END)
            break;
        spu_write_decrementer(0xffffffffu);
        const uint32_t from = spu_read_decrementer();
        answer.dma_ticks = 0;
        answer.refills = 0;
        mfc_get(&order, orders + number % WORKER_SLOTS * sizeof(order), sizeof(order), TAG_ORDER, 0, 0);
        wait_all(1u << TAG_ORDER);

        answer.voices = mix_block(&state, &order, &source, &out);

        /* First the sound, then the answer, then the event: each one only when
         * the one before it is in main memory. */
        mfc_put(&out, order.out, sizeof(out), TAG_OUT, 0, 0);
        wait_all(1u << TAG_OUT);
        answer.ticks = from - spu_read_decrementer();
        answer.number = number;
        mfc_put(&answer, order.answer, sizeof(answer), TAG_ORDER, 0, 0);
        wait_all(1u << TAG_ORDER);
        /* Not sys_spu_thread_send_event: its reply would come through the
         * mailbox of the orders.  An event that is lost costs the PPU a few
         * milliseconds, see mixer_take. */
        sys_spu_thread_throw_event(WORKER_EVENT_PORT, number, 0);
    }
    /* No transfer may outlive the program. */
    if (busy)
        refills_done(wait_all(busy));
    sys_spu_thread_exit(0);
    return 0;
}
