/* first-malloc (SPU side): the first malloc of a program whose heap starts
 * `pad` bytes further up.  Exit status: 0 = the block is there, aligned and
 * writable; 1 = NULL; 2 = misaligned; 3 = sbrk failed.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/spu_thread.h>

int main(uint64_t pad, uint64_t size, uint64_t a3, uint64_t a4)
{
    (void)a3;
    (void)a4;
    if (sbrk((int)pad) == (void *)-1)
        sys_spu_thread_exit(3);
    void *volatile block = malloc((size_t)size);
    if (!block)
        sys_spu_thread_exit(1);
    if ((uintptr_t)block & 15)
        sys_spu_thread_exit(2);
    memset(block, 0x5a, (size_t)size);
    sys_spu_thread_exit(0);
    return 0;
}
