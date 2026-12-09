/* The libmstream SPU worker's ELF image (spu/ms_worker.c, linked by the
 * Makefile), embedded in the PPU archive for sys_spu_image_import.  The image
 * holds no PPU addresses (they arrive through the job record), so its bytes are
 * included as they are. */
	.section .rodata.ms_worker_spu_elf,"a",@progbits
	.balign 128
	.globl ms_worker_spu_elf
	.type ms_worker_spu_elf, @object
ms_worker_spu_elf:
	.incbin "ms_worker.elf"
	.size ms_worker_spu_elf, . - ms_worker_spu_elf
	.section .note.GNU-stack,"",@progbits
