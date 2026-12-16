/* _exit for a Raw SPU: it stops with code 0, as after a program for a Raw SPU
 * is expected.  Started again without a new entry address, it stops again. */
	.text
	.globl	_exit
	.type	_exit, @function
	.align	3
_exit:
	stop	0
	br	_exit
	.size	_exit, . - _exit
