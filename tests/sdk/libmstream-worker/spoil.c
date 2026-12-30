/* ms_fx_render.c for the host, and a way to overwrite its `store`: no batch may count on what an earlier one left. */
#include "ms_fx_render.c"
void spoil_store(void);
void spoil_store(void) { memset(store, 0xFF, sizeof store); }
