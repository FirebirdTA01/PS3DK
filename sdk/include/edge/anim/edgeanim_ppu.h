/* edge/anim/edgeanim_ppu.h - the PPU side of libedgeanim (-ledgeanim): memory
   for poses that do not fit in the local stores, and single joints.  The work
   on whole poses is on the SPUs, <edge/anim/edgeanim_spu.h>.

   Guide: docs/edge-animation.md.  */
#ifndef PS3DK_EDGEANIM_PPU_H
#define PS3DK_EDGEANIM_PPU_H

#include <stddef.h>
#include <edge/anim/edgeanim_structs_ps3.h>
#include <edge/anim/edgeanim_common.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Memory for the poses that each SPU in the mask (bit 0: SPU 0) can put aside;
   the block has edgeAnimComputeExternalStorageSize(same arguments) bytes,
   aligned to 16.  None: 0 for the last three.  The SPUs read the context.  */
void edgeAnimPpuInitialize(EdgeAnimPpuContext *ppuContext, unsigned int numSpus,
    int spuExternalStorageMask EDGE_ANIM_OR_(0), size_t sizeExternalStoragePerSpu EDGE_ANIM_OR_(0),
    void *externalStorageBlock EDGE_ANIM_OR_(0));
void edgeAnimPpuFinalize(EdgeAnimPpuContext *ppuContext);
size_t edgeAnimComputeExternalStorageSize(unsigned int numSpus, int spuExternalStorageMask,
    size_t sizeExternalStoragePerSpu);

/* One joint or one user channel at a time in seconds, from 0 to the duration.
   Slow: for single joints and for set-up.  */
void edgeAnimEvaluateJoint(EdgeAnimJointTransform *outputJoint, const EdgeAnimAnimation *anim,
    const EdgeAnimSkeleton *skel, uint32_t jointIndex, float evalTime);
float edgeAnimEvaluateUserChannel(const EdgeAnimAnimation *anim, const EdgeAnimSkeleton *skel,
    uint32_t channelIndex, float evalTime);

#ifdef __cplusplus
}
#endif

#endif
