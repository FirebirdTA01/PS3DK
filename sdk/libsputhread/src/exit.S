/* _exit for an SPU thread: exit() and a return from main end here.  The C
 * library's own _exit stops with code 0x2000, which LV2 does not know; the
 * thread group then never ends. */
	.text
	.globl	_exit
	.type	_exit, @function
	.align	3
_exit:
	br	sys_spu_thread_exit
	.size	_exit, . - _exit
