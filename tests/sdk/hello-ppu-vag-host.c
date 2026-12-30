/* hello-ppu-vag-host.c - runs the decoder and the comparison of
 * samples/audio/hello-ppu-vag on the PC, for hello-ppu-vag-test.sh.
 *
 *   dump FILE.vag BLOCKS OUT.raw    the next BLOCKS blocks as a player hears them, 16 bit little endian
 *   check FILE.vag FILE.wav         the sample's comparison of the first pass
 *
 * Every file lies in a buffer of exactly its size, so that AddressSanitizer
 * sees a read behind its end.  Exit status: 0 good, 1 refused or different,
 * 2 wrong use.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "vag.h"

static uint8_t *load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    uint8_t *data = malloc(*size ? *size : 1u);
    if (!data || fread(data, 1, *size, f) != *size) { perror(path); exit(2); }
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    size_t size;
    uint8_t *file = load(argv[2], &size);
    vag_sound sound;
    const char *why = vag_open(&sound, file, size);
    if (why) {
        printf("FAIL %s\n", why);
        free(file);
        return 1;
    }
    int rc = 0;
    if (strcmp(argv[1], "dump") == 0 && argc == 5) {
        FILE *out = fopen(argv[4], "wb");
        if (!out) { perror(argv[4]); return 2; }
        int16_t pcm[VAG_BLOCK_SAMPLES];
        for (long n = atol(argv[3]); n > 0 && vag_next(&sound, pcm); n--)
            for (unsigned i = 0; i < VAG_BLOCK_SAMPLES; i++) {
                const uint16_t s = (uint16_t)pcm[i];
                fputc(s & 0xff, out);
                fputc(s >> 8, out);
            }
        fclose(out);
        printf("OK blocks=%u loop_start=%d rate=%u\n", (unsigned)sound.count,
               sound.looped ? (int)sound.loop_start : -1, (unsigned)sound.rate);
    } else if (strcmp(argv[1], "check") == 0) {
        size_t wav_size;
        uint8_t *wav = load(argv[3], &wav_size);
        uint32_t compared = 0;
        why = check_first_pass(&sound, wav, wav_size, &compared);
        printf("%s compared=%u\n", why ? why : "OK", (unsigned)compared);
        rc = why != NULL;
        free(wav);
    } else {
        rc = 2;
    }
    free(file);
    return rc;
}
