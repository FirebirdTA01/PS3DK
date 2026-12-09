/* The libmstream SPURS task worker image (spu/ms_worker.c built with -DMS_WORKER_SPURS, linked by the
 * Makefile), embedded in the PPU archive for cellSpursCreateTask.  The image
 * holds no PPU addresses (they arrive through the job record), so its bytes are
 * included as they are. */
	.section .rodata.ms_worker_task_elf,"a",@progbits
	.balign 128
	.globl ms_worker_task_elf
	.type ms_worker_task_elf, @object
ms_worker_task_elf:
	.incbin "ms_worker_task.elf"
	.size ms_worker_task_elf, . - ms_worker_task_elf
	.section .note.GNU-stack,"",@progbits
