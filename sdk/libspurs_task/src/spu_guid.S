/* __SPU_GUID for programs that read it and have no startup file that defines
 * it (SPU thread programs, policy modules).  The linker fills the section
 * with the program's identity; see docs/spurs-driver-startup.md. */
	.section	.SpuGUID, "ax", @progbits
	.align	4
	.global	__SPU_GUID
	.type	__SPU_GUID, @object
__SPU_GUID:
	.zero	16
	.size	__SPU_GUID, . - __SPU_GUID
