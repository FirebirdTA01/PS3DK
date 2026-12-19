/* What the module publishes; included by the module and by the loader. */
#ifndef SOURCE_EXPORTS_H
#define SOURCE_EXPORTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* library src_math */
int src_add(int a, int b);
int src_scale(int v);

/* library src_state */
uint32_t src_count(void);

#ifdef SOURCE_EXPORTS_MODULE
extern int src_factor;
#else
/* An imported variable is reached through the slot <name>_vslot of the import
 * archive; Lv-2 stores the variable's address there when the module starts. */
extern volatile const uint32_t src_factor_vslot;
#define src_factor (*(int *)(uintptr_t)src_factor_vslot)
#endif

#ifdef __cplusplus
}
#endif

#endif /* SOURCE_EXPORTS_H */
