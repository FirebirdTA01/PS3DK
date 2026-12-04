/* checks.h - result record shared by the PPU harness and the SPU program.
 * 16-byte aligned, a multiple of 16 bytes, for the SPU's DMA back. */
#ifndef VECTORMATH_SOA_CHECKS_H
#define VECTORMATH_SOA_CHECKS_H

#include <stdint.h>

struct vm_result {
	uint32_t checks;
	uint32_t failures;
	uint32_t first_failed_line;
	uint32_t pad;
} __attribute__((aligned(16)));

#define VM_CHECK(r, cond) \
	do { \
		++(r)->checks; \
		if (!(cond)) { \
			if (!(r)->failures) (r)->first_failed_line = __LINE__; \
			++(r)->failures; \
		} \
	} while (0)

#ifdef __cplusplus
extern "C" {
#endif
void vm_c_checks(struct vm_result *r);
void vm_cxx_checks(struct vm_result *r);
#ifdef __cplusplus
}
#endif

#endif
