/* The libmstream SPU worker's ELF image (spu/ms_worker.c, linked by the
 * Makefile), embedded in the PPU archive for sys_spu_image_import.  The image
 * holds no PPU addresses (they arrive through the job record), so its bytes are
 * included as they are. */
	.section .rodata.__ps3dk_ms_worker_spu_elf,"a",@progbits
	.balign 128
	.globl __ps3dk_ms_worker_spu_elf
	.type __ps3dk_ms_worker_spu_elf, @object
__ps3dk_ms_worker_spu_elf:
	.incbin "ms_worker.elf"
	.size __ps3dk_ms_worker_spu_elf, . - __ps3dk_ms_worker_spu_elf
	.section .rodata.__ps3dk_ms_fx_worker_spu_elf,"a",@progbits
	.balign 128
	.globl __ps3dk_ms_fx_worker_spu_elf
	.type __ps3dk_ms_fx_worker_spu_elf, @object
__ps3dk_ms_fx_worker_spu_elf:
	.incbin "ms_fx_worker.elf"
	.size __ps3dk_ms_fx_worker_spu_elf, . - __ps3dk_ms_fx_worker_spu_elf
	.section .note.GNU-stack,"",@progbits
