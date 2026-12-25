/* Host helper of compact_parameter_tree_check.py: lists a CGB program through
 * the runtime's lookup functions and through PSGL's parameters, and prints
 * what a given name finds. */
#include "cg_internal.h"
#include <cell/cgb.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    FILE *file = argc > 1 ? fopen(argv[1], "rb") : NULL;
    static unsigned char binary[65536];
    CellCgbProgram program;
    uint32_t size;
    if (!file) return 2;
    size = (uint32_t)fread(binary, 1, sizeof(binary), file);
    fclose(file);
    if (cellCgbRead(binary, size, &program) != CELL_CGB_OK) return 3;
    for (uint32_t i = 0; i < cellCgbMapGetLength(&program); i++) {
        char name[128], cut[5], none = 'x';
        uint32_t full = sizeof(name), part = sizeof(cut), zero = 0;
        cellCgbMapGetName(&program, i, &none, &zero);
        if (none != 'x') return 4;
        cellCgbMapGetName(&program, i, name, &full);
        cellCgbMapGetName(&program, i, cut, &part);
        printf("%u %s %u %u %s %u\n", (unsigned)i, name, (unsigned)full,
               (unsigned)cellCgbMapGetValue(&program, i), cut,
               (unsigned)cellCgbMapLookup(&program, name));
    }
    CGcontext context = cgCreateContext();
    CGprogram psgl = psgl_cg_create_program_from_memory(
        context, binary, size, cellCgbGetProfile(&program) == CELL_CGB_PROFILE_VERTEX
        ? CG_PROFILE_SCE_VP_RSX : CG_PROFILE_SCE_FP_RSX);
    if (!psgl) return 5;
    for (CGparameter p = cgGetFirstParameter(psgl, CG_PROGRAM); p; p = cgGetNextParameter(p))
        printf("P %s\n", cgGetParameterName(p));
    for (int i = 2; i < argc; i++) {
        CGparameter p = cgGetNamedParameter(psgl, argv[i]);
        printf("? %s|%u|%s\n", argv[i], (unsigned)cellCgbMapLookup(&program, argv[i]),
               p ? cgGetParameterName(p) : "-");
    }
    return 0;
}
