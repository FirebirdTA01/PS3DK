/* hello-raw-spu-printf, SPU side: every kind of argument, then the sum of the
 * returned lengths as the answer, and stop code 0x55. */
#include <spu_mfcio.h>
#include <spu_printf.h>

int main(void)
{
    int length = spu_printf("raw SPU: hello\n");

    length += spu_printf("raw SPU: %c, %o, %d, 0x%x, 0X%X, %4d, \"%s\"\n",
                         'a', 10, -20, 30, 40, 50, "text");
    length += spu_printf("raw SPU: %.3f, %lld, %08x, 100%%\n",
                         1.5, 1234567890123ll, 0xbeef);
    /* More than the buffer on the PPU side holds at once. */
    length += spu_printf("raw SPU: %s%s%s\n",
                         "0123456789012345678901234567890123456789012345678901234567890123",
                         "abcdefghijabcdefghijabcdefghijabcdefghijabcdefghijabcdefghijabcd",
                         "0123456789012345678901234567890123456789012345678901234567890123");
    spu_write_out_mbox((unsigned)length);
    spu_stop(0x55);
    return 0;
}
