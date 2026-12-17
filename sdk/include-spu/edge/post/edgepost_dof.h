/* edge/post/edgepost_dof.h - depth of field.

   Fuzziness says how far out of focus a pixel is.  Near fuzziness is a float.  The
   result of edgePostExtractFarFuzziness, which is the alpha of the input of
   edgePostDof, is an unsigned word: 0 to 0xffffffff for 0 to 1, as
   spu_convtu(x, 32) makes it.  */
#ifndef PS3DK_EDGEPOST_DOF_H
#define PS3DK_EDGEPOST_DOF_H

#include <spu_intrinsics.h>
#include <edge/post/edgepost.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Offsets x, y, 0, 0 in pixels, up to 8 across and 7 down.  */
extern const vec_float4 g_edgePostDefaultDof16Taps[];
extern const vec_float4 g_edgePostDefaultDof36Taps[];

/* Color (argb8, or four floats) as floats, with the fuzziness in place of alpha.
   Output can be COLORS.  */
void edgePostInitializeDofInputBuffer(void *output, const void *colors, const void *fuzziness, uint32_t count);
void edgePostInitializeDofInputBufferF4(void *output, const void *colors, const void *fuzziness, uint32_t count);

/* One row.  Each pixel becomes the mean of itself and the pixels at the offsets,
   which shrink with its own fuzziness; a sharp pixel counts little for its
   neighbours.  Alpha is the fuzziness.  To argb8 or fx16; with 16 offsets or any
   number.  The input needs a border as wide as the largest offset.  */
void edgePostDof(void *output, const void *input, uint32_t stride, uint32_t count, const vec_float4 *tapOffsetTable);
void edgePostDof_FX16(void *output, const void *input, uint32_t stride, uint32_t count, const vec_float4 *tapOffsetTable);
void edgePostDofVsc(void *output, const void *input, uint32_t stride, uint32_t count, const vec_float4 *tapOffsetTable,
                    unsigned numSamples);
void edgePostDofVsc_FX16(void *output, const void *input, uint32_t stride, uint32_t count, const vec_float4 *tapOffsetTable,
                         unsigned numSamples);

/* From linear depth, floats: 1 nearer than nearFuzzy, 0 behind nearSharp, at most
   maxFuzziness.  The same two numbers: 0.  */
void edgePostExtractNearFuzziness(void *output, const void *input, uint32_t count, float nearFuzzy, float nearSharp,
                                  float maxFuzziness);
/* 0 nearer than farSharp, 1 behind farFuzzy, plus the near fuzziness, at most
   maxFuzziness.  Output: words, see above.  The last argument has no effect.  */
void edgePostExtractFarFuzziness(void *output, const void *input, const void *nearFuzziness, uint32_t count,
                                 float farSharp, float farFuzzy, float maxFuzziness, float defaultLeakFactor
#ifdef __cplusplus
                                 = 0.4f
#endif
                                 );

#ifdef __cplusplus
}
#endif

#endif
