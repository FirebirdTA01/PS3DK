/* hello-raw-spu-printf - spu_printf from a Raw SPU.
 *
 * The SPU writes the address of its arguments to the outbound mailbox and an
 * event word to the interrupt mailbox.  That starts our interrupt thread,
 * which prints with raw_spu_printf and sends two words back: 0, then the
 * number of characters, which spu_printf returns on the SPU. */
#include <stdint.h>
#include <stdio.h>

#include <spu_printf.h>
#include <sys/interrupt.h>
#include <sys/ppu_thread.h>
#include <sys/raw_spu.h>
#include <sys/spu_initialize.h>
#include <sys/spu_utility.h>
#include <sys/timer.h>

#include "spu_hello_bin.h"

#define CLASS_MAILBOX  2            /* class 2: mailbox, stop and others */
#define STAT_MAILBOX   1ull
#define EVENT_PRINTF   1            /* top byte of the interrupt mailbox */
#define STACK_SIZE     4096
#define SPU_RUN        1u           /* SPU_RunCntl */
#define SPU_RUNNING    1u           /* SPU_Status */

/* 15 + 46 + 46 + 202 characters of spu/hello.c */
#define ALL_CHARACTERS 309

static volatile unsigned int messages, others;

static void mailbox_interrupt(uint64_t arg)
{
    const sys_raw_spu_t id = (sys_raw_spu_t)arg;
    uint64_t stat = 0;
    uint32_t event = 0;

    sys_raw_spu_get_int_stat(id, CLASS_MAILBOX, &stat);
    if (stat & STAT_MAILBOX) {
        sys_raw_spu_read_puint_mb(id, &event);
        const uint32_t args = sys_raw_spu_mmio_read(id, SPU_Out_MBox);
        int length = 0;
        if (event >> 24 == EVENT_PRINTF) {
            length = raw_spu_printf(LS_BASE_ADDR(id), args);
            messages++;
        } else {
            others++;
        }
        sys_raw_spu_set_int_stat(id, CLASS_MAILBOX, STAT_MAILBOX);
        sys_raw_spu_mmio_write(id, SPU_In_MBox, 0);
        sys_raw_spu_mmio_write(id, SPU_In_MBox, (uint32_t)length);
    }
    sys_raw_spu_set_int_stat(id, CLASS_MAILBOX, stat & ~STAT_MAILBOX);
    sys_interrupt_thread_eoi();
}

static int fail(const char *what, unsigned int got)
{
    printf("RAW_SPU_PRINTF FAIL: %s: %#x\n", what, got);
    return 1;
}

int main(void)
{
    sys_raw_spu_t id;
    sys_spu_image_t image;
    sys_ppu_thread_t thread;
    sys_interrupt_tag_t tag;
    sys_interrupt_thread_handle_t handler;
    int rc;

    printf("raw-spu-printf: start\n");
    if ((rc = sys_spu_initialize(6, 1)) != 0) return fail("sys_spu_initialize", rc);
    if ((rc = sys_raw_spu_create(&id, NULL)) != 0) return fail("sys_raw_spu_create", rc);
    if ((rc = sys_spu_image_import(&image, spu_hello_bin, SYS_SPU_IMAGE_DIRECT)) != 0)
        return fail("sys_spu_image_import", rc);
    if ((rc = sys_raw_spu_image_load(id, &image)) != 0) return fail("sys_raw_spu_image_load", rc);

    if ((rc = sys_ppu_thread_create(&thread, mailbox_interrupt, 0, 1, STACK_SIZE,
                                    SYS_PPU_THREAD_CREATE_INTERRUPT, "raw_spu_mailbox")) != 0)
        return fail("sys_ppu_thread_create", rc);
    if ((rc = sys_raw_spu_create_interrupt_tag(id, CLASS_MAILBOX, SYS_HW_THREAD_ANY, &tag)) != 0)
        return fail("sys_raw_spu_create_interrupt_tag", rc);
    if ((rc = sys_interrupt_thread_establish(&handler, tag, thread, id)) != 0)
        return fail("sys_interrupt_thread_establish", rc);
    if ((rc = sys_raw_spu_set_int_mask(id, CLASS_MAILBOX, STAT_MAILBOX)) != 0)
        return fail("sys_raw_spu_set_int_mask", rc);

    sys_raw_spu_mmio_write(id, SPU_NPC, image.entry_point);
    sys_raw_spu_mmio_write(id, SPU_RunCntl, SPU_RUN);

    uint32_t status = 0;
    for (int i = 0; i < 3000; i++) {
        sys_timer_usleep(1000);
        status = sys_raw_spu_mmio_read(id, SPU_Status);
        if (!(status & SPU_RUNNING))
            break;
    }
    const uint32_t length = sys_raw_spu_mmio_read(id, SPU_Out_MBox);

    sys_interrupt_thread_disestablish(handler);
    sys_interrupt_tag_destroy(tag);
    sys_spu_image_close(&image);
    sys_raw_spu_destroy(id);

    printf("raw-spu-printf: %u messages, %u characters, SPU_Status %#x\n",
           messages, (unsigned)length, (unsigned)status);
    if (status >> 16 != 0x55) return fail("stop code", status);
    if (messages != 4 || others) return fail("messages", messages);
    if (length != ALL_CHARACTERS) return fail("characters", length);
    printf("RAW_SPU_PRINTF PASS\n");
    return 0;
}
