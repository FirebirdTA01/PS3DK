/* check.h - compares the decoder with `vagconv decode`, sample by sample. */
#ifndef CHECK_H
#define CHECK_H

#include <stddef.h>
#include <stdint.h>

#include "vag.h"

/* Decodes one pass of `sound` (a copy; the caller's does not move) and compares
 * it with the samples of the WAV file that `vagconv decode` wrote.  Returns
 * NULL when all are equal, or what is wrong.  `compared` receives the number of
 * equal samples: at a difference, that is also the place of the first one. */
const char *check_first_pass(const vag_sound *sound, const void *wav, size_t size, uint32_t *compared);

#endif /* CHECK_H */
