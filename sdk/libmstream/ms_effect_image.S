/* One ready-made effect (effects/), as an object to link: the SPU program between
 * _binary_<name>_pic_start and _binary_<name>_pic_end.  The Makefile defines EFFECT.
 * The section is writable because applications may declare the symbols without const. */
#define CAT_(a, b, c) a ## b ## c
#define CAT(a, b, c)  CAT_(a, b, c)
#define STR_(x)       #x
#define STR(x)        STR_(x)
#define SYM(part)     CAT(_binary_, EFFECT, _pic_ ## part)
#define START         SYM(start)
#define END           SYM(end)
#define SIZE          SYM(size)
	.section .data.spu_effect,"aw",@progbits
	.balign 128
	.globl START
	.type START, @object
START:
	.incbin STR(EFFECT.pic)
	.globl END
END:
	.size START, . - START
	.balign 128
	.globl SIZE
	.set SIZE, END - START
	.section .note.GNU-stack,"",@progbits
