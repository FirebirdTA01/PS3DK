/* Included before every source of hello-spu-vag on the PC: main memory is the
 * one of the DMA mock, and an effective address is an offset into it. */
#ifndef HELLO_SPU_VAG_HOST_H
#define HELLO_SPU_VAG_HOST_H

#include <stdint.h>

#include "mfc_mock.h"

#define MIX_EA(pointer)  ((uint64_t)((const uint8_t *)(pointer) - mfc_mock_memory))
#define MIX_POINTER(ea)  ((const uint8_t *)mfc_mock_memory + (ea))
#define MIXER_MEMORY     ((mixer_memory *)(void *)(mfc_mock_memory + 0x10000))

#endif /* HELLO_SPU_VAG_HOST_H */
