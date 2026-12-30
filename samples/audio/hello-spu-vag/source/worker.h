/* worker.h - what the PPU and the SPU program agree on, beside mix.h. */
#ifndef WORKER_H
#define WORKER_H

#define WORKER_SLOTS       2u   /* orders under way: order n lies in slot n % 2 */
#define WORKER_END         0u   /* in the mailbox: no more orders */
#define WORKER_EVENT_PORT  16u

#endif /* WORKER_H */
