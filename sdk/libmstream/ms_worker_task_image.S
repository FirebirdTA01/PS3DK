/* The libmstream SPURS task worker image (spu/ms_worker.c built with -DMS_WORKER_SPURS, linked by the
 * Makefile), embedded in the PPU archive for cellSpursCreateTask.  The image
 * holds no PPU addresses (they arrive through the job record), so its bytes are
 * included as they are. */
	.section .rodata.__ps3dk_ms_worker_task_elf,"a",@progbits
	.balign 128
	.globl __ps3dk_ms_worker_task_elf
	.type __ps3dk_ms_worker_task_elf, @object
__ps3dk_ms_worker_task_elf:
	.incbin "ms_worker_task.elf"
	.size __ps3dk_ms_worker_task_elf, . - __ps3dk_ms_worker_task_elf
	.section .rodata.__ps3dk_ms_fx_worker_task_elf,"a",@progbits
	.balign 128
	.globl __ps3dk_ms_fx_worker_task_elf
	.type __ps3dk_ms_fx_worker_task_elf, @object
__ps3dk_ms_fx_worker_task_elf:
	.incbin "ms_fx_worker_task.elf"
	.size __ps3dk_ms_fx_worker_task_elf, . - __ps3dk_ms_fx_worker_task_elf
	.section .note.GNU-stack,"",@progbits
