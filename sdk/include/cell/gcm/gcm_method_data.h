/*! \file cell/gcm/gcm_method_data.h
 \brief Command-word builders: the method header and the data words of the
        commands the cellGcmSet* functions emit, for code that writes a
        command buffer itself (SPU command contexts, prebuilt buffers).

 CELL_GCM_METHOD_HEADER_<NAME>(...)  the method header word: the command's
     method offset (for a unit or attribute when it takes `index`) and the
     count of data words that follow.  A *_NI header is non-incrementing:
     every data word goes to the same method.
 CELL_GCM_METHOD_DATA_<NAME>(...)    one data word, packed exactly as the
     matching cellGcmSet* function packs it.

 Every word here equals the word the corresponding cellGcmSet* function
 writes for the same arguments (tests/sdk/gcm-method-data-test.sh checks
 each one against the real emitter).  Arguments are evaluated once each,
 cast to 32 bits before shifting; values outside a field's width are not
 masked unless the emitter masks them too.
*/
#ifndef __PS3DK_CELL_GCM_METHOD_DATA_H__
#define __PS3DK_CELL_GCM_METHOD_DATA_H__

#include <stdint.h>
#include <rsx/nv40.h>

/* Method header: count in bits 18-28, method offset in bits 2-12; bit 30
 * selects non-incrementing. */
#define CELL_GCM_METHOD(method, count) \
	((uint32_t)(((uint32_t)(count) << 18) | (uint32_t)(method)))
#define CELL_GCM_METHOD_NI(method, count) \
	(CELL_GCM_METHOD((method), (count)) | 0x40000000u)

/* Fragment texture methods not named by <rsx/nv40.h>. */
#define __PS3DK_GCM_MD_TEXTURE_CONTROL2(i)          (0x0b00u + 4u * (uint32_t)(i))
/* Vertex texture methods. */
#define __PS3DK_GCM_MD_VERTEX_TEXTURE_OFFSET(i)     (0x0900u + 32u * (uint32_t)(i))
#define __PS3DK_GCM_MD_VERTEX_TEXTURE_CONTROL3(i)   (0x0910u + 32u * (uint32_t)(i))
#define __PS3DK_GCM_MD_VERTEX_TEXTURE_IMAGE_RECT(i) (0x0918u + 32u * (uint32_t)(i))

/* ---- Method headers ----------------------------------------------------- */

#define CELL_GCM_METHOD_HEADER_INVALIDATE_VERTEX_FILE(num) \
	CELL_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, (num))
#define CELL_GCM_METHOD_HEADER_INDEX_ARRAY_OFFSET(num) \
	CELL_GCM_METHOD(NV40TCL_VB_INDEX_BATCH_OFFSET, (num))
#define CELL_GCM_METHOD_HEADER_DRAW_INDEX_ARRAY(num) \
	CELL_GCM_METHOD(NV40TCL_VB_INDEX_BATCH_DRAW, (num))
#define CELL_GCM_METHOD_HEADER_DRAW_INDEX_ARRAY_NI(num) \
	CELL_GCM_METHOD_NI(NV40TCL_VB_INDEX_BATCH_DRAW, (num))
#define CELL_GCM_METHOD_HEADER_BEGIN_END(num) \
	CELL_GCM_METHOD(NV40TCL_BEGIN_END, (num))

#define CELL_GCM_METHOD_HEADER_VERTEX_DATA_ARRAY_FORMAT(index, num) \
	CELL_GCM_METHOD(NV40TCL_VTXFMT(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_DATA_ARRAY_OFFSET(index, num) \
	CELL_GCM_METHOD(NV40TCL_VTXBUF_ADDRESS(index), (num))

#define CELL_GCM_METHOD_HEADER_TEXTURE_OFFSET(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_OFFSET(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_ADDRESS(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_WRAP(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_FILTER(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_FILTER(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_IMAGE_RECT(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_SIZE0(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_BORDER_COLOR(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_BORDER_COLOR(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL0(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_ENABLE(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL1(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_SWIZZLE(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL2(index, num) \
	CELL_GCM_METHOD(__PS3DK_GCM_MD_TEXTURE_CONTROL2(index), (num))
#define CELL_GCM_METHOD_HEADER_TEXTURE_CONTROL3(index, num) \
	CELL_GCM_METHOD(NV40TCL_TEX_SIZE1(index), (num))

#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_OFFSET(index, num) \
	CELL_GCM_METHOD(__PS3DK_GCM_MD_VERTEX_TEXTURE_OFFSET(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_ADDRESS(index, num) \
	CELL_GCM_METHOD(NV40TCL_VP_TEXTURE_ADDRESS(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_CONTROL0(index, num) \
	CELL_GCM_METHOD(NV40TCL_VP_TEXTURE_CONTROL0(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_FILTER(index, num) \
	CELL_GCM_METHOD(NV40TCL_VP_TEXTURE_FILTER(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_BORDER_COLOR(index, num) \
	CELL_GCM_METHOD(NV40TCL_VP_TEXTURE_BORDER_COLOR(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_CONTROL3(index, num) \
	CELL_GCM_METHOD(__PS3DK_GCM_MD_VERTEX_TEXTURE_CONTROL3(index), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TEXTURE_IMAGE_RECT(index, num) \
	CELL_GCM_METHOD(__PS3DK_GCM_MD_VERTEX_TEXTURE_IMAGE_RECT(index), (num))

#define CELL_GCM_METHOD_HEADER_VERTEX_PROGRAM(num) \
	CELL_GCM_METHOD(NV40TCL_VP_UPLOAD_INST(0), (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_PROGRAM_LOAD(num) \
	CELL_GCM_METHOD(NV40TCL_VP_UPLOAD_FROM_ID, (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_PROGRAM_START(num) \
	CELL_GCM_METHOD(NV40TCL_VP_START_FROM_ID, (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_TIMEOUT(num) \
	CELL_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_CONSTANT_LOAD(num) \
	CELL_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, (num))
#define CELL_GCM_METHOD_HEADER_VERTEX_ATTRIB_INPUT_MASK() \
	CELL_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1)

/* ---- Data words ----------------------------------------------------------- */

#define CELL_GCM_METHOD_DATA_VERTEX_DATA_ARRAY_FORMAT(frequency, stride, size, type) \
	((uint32_t)(((uint32_t)(frequency) << 16) \
	          | ((uint32_t)(stride) << NV40TCL_VTXFMT_STRIDE_SHIFT) \
	          | ((uint32_t)(size) << NV40TCL_VTXFMT_SIZE_SHIFT) \
	          | (uint32_t)(type)))
#define CELL_GCM_METHOD_DATA_VERTEX_DATA_ARRAY_OFFSET(location, offset) \
	((uint32_t)(((uint32_t)(location) << 31) | (uint32_t)(offset)))

#define CELL_GCM_METHOD_DATA_TEXTURE_OFFSET(offset) ((uint32_t)(offset))
/* Format word: location + 1 in bits 0-1, cubemap bit 2, border bit 3 (1 = no
 * border, what cellGcmSetTexture uses), dimension, format, mipmap count, and
 * the 0x8000 bit the hardware requires on every sampler path. */
#define CELL_GCM_METHOD_DATA_TEXTURE_BORDER_FORMAT(location, cubemap, dimension, format, mipmap, border) \
	((uint32_t)(((uint32_t)(location) + 1u) \
	          | ((uint32_t)(cubemap) << 2) \
	          | (((uint32_t)(border) & 1u) << 3) \
	          | ((uint32_t)(dimension) << NV40TCL_TEX_FORMAT_DIMS_SHIFT) \
	          | ((uint32_t)(format) << NV40TCL_TEX_FORMAT_FORMAT_SHIFT) \
	          | ((uint32_t)(mipmap) << NV40TCL_TEX_FORMAT_MIPMAP_COUNT_SHIFT) \
	          | 0x8000u))
#define CELL_GCM_METHOD_DATA_TEXTURE_FORMAT(location, cubemap, dimension, format, mipmap) \
	CELL_GCM_METHOD_DATA_TEXTURE_BORDER_FORMAT(location, cubemap, dimension, format, mipmap, 1)
/* Address word: wrap S bits 0-3, aniso bias 4-7, wrap T 8-11, unsigned
 * remap 12-15, wrap R 16-19, gamma 20-23, zfunc 28-31. */
#define CELL_GCM_METHOD_DATA_TEXTURE_ADDRESS(wraps, wrapt, wrapr, unsignedRemap, zfunc, gamma, anisoBias) \
	((uint32_t)((uint32_t)(wraps) | ((uint32_t)(anisoBias) << 4) \
	          | ((uint32_t)(wrapt) << 8) | ((uint32_t)(unsignedRemap) << 12) \
	          | ((uint32_t)(wrapr) << 16) | ((uint32_t)(gamma) << 20) \
	          | ((uint32_t)(zfunc) << 28)))
/* Control 0: alpha kill bits 2-3, max aniso 4-6, max lod 7-18, min lod
 * 19-30, enable bit 31. */
#define CELL_GCM_METHOD_DATA_TEXTURE_CONTROL0_ALPHA_KILL(enable, minlod, maxlod, maxaniso, alphakill) \
	((uint32_t)(((uint32_t)(enable) << NV40TCL_TEX_ENABLE_SHIFT) \
	          | ((uint32_t)(minlod) << NV40TCL_TEX_MINLOD_SHIFT) \
	          | ((uint32_t)(maxlod) << NV40TCL_TEX_MAXLOD_SHIFT) \
	          | ((uint32_t)(maxaniso) << NV40TCL_TEX_MAXANISO_SHIFT) \
	          | ((uint32_t)(alphakill) << 2)))
#define CELL_GCM_METHOD_DATA_TEXTURE_CONTROL0(enable, minlod, maxlod, maxaniso) \
	CELL_GCM_METHOD_DATA_TEXTURE_CONTROL0_ALPHA_KILL(enable, minlod, maxlod, maxaniso, 0)
/* Control 1, the component remap (CellGcmTexture.remap): inputs A R G B in
 * bits 0-7, outputs A R G B in bits 8-15, remap order bit 16. */
#define CELL_GCM_METHOD_DATA_TEXTURE_CONTROL1(RemapOrder, OutB, OutG, OutR, OutA, InB, InG, InR, InA) \
	((uint32_t)(((uint32_t)(RemapOrder) << 16) \
	          | ((uint32_t)(OutB) << 14) | ((uint32_t)(OutG) << 12) \
	          | ((uint32_t)(OutR) << 10) | ((uint32_t)(OutA) << 8) \
	          | ((uint32_t)(InB) << 6) | ((uint32_t)(InG) << 4) \
	          | ((uint32_t)(InR) << 2) | (uint32_t)(InA)))
/* Filter: LOD bias bits 0-12, conv, min, mag; signed A R G B bits 28-31. */
#define CELL_GCM_METHOD_DATA_TEXTURE_FILTER_SIGNED(bias, min, mag, conv, as, rs, gs, bs) \
	((uint32_t)(((uint32_t)(mag) << NV40TCL_TEX_FILTER_MAG_SHIFT) \
	          | ((uint32_t)(min) << NV40TCL_TEX_FILTER_MIN_SHIFT) \
	          | ((uint32_t)(conv) << NV40TCL_TEX_FILTER_CONV_SHIFT) \
	          | ((uint32_t)(bias) & 0x1fffu) \
	          | ((uint32_t)(as) << 28) | ((uint32_t)(rs) << 29) \
	          | ((uint32_t)(gs) << 30) | ((uint32_t)(bs) << 31)))
#define CELL_GCM_METHOD_DATA_TEXTURE_FILTER(bias, min, mag, conv) \
	CELL_GCM_METHOD_DATA_TEXTURE_FILTER_SIGNED(bias, min, mag, conv, 0, 0, 0, 0)
#define CELL_GCM_METHOD_DATA_TEXTURE_IMAGE_RECT(height, width) \
	((uint32_t)(((uint32_t)(width) << NV40TCL_TEX_SIZE0_W_SHIFT) | (uint32_t)(height)))
#define CELL_GCM_METHOD_DATA_TEXTURE_BORDER_COLOR(color) ((uint32_t)(color))
/* Control 2, filtering optimisation: slope bits 0-5, iso bit 6, aniso bit
 * 7, and the fixed 0x2d in bits 8-15. */
#define CELL_GCM_METHOD_DATA_TEXTURE_CONTROL2(slope, iso, aniso) \
	((uint32_t)((uint32_t)(slope) | ((uint32_t)(iso) << 6) \
	          | ((uint32_t)(aniso) << 7) | (0x2du << 8)))
#define CELL_GCM_METHOD_DATA_TEXTURE_CONTROL3(pitch, depth) \
	((uint32_t)(((uint32_t)(depth) << NV40TCL_TEX_SIZE1_DEPTH_SHIFT) | (uint32_t)(pitch)))

#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_OFFSET(offset) ((uint32_t)(offset))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_FORMAT(location, dimension, format, mipmap) \
	((uint32_t)(((uint32_t)(location) + 1u) | ((uint32_t)(dimension) << 4) \
	          | ((uint32_t)(format) << 8) | ((uint32_t)(mipmap) << 16)))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_ADDRESS(wraps, wrapt) \
	((uint32_t)((uint32_t)(wraps) | ((uint32_t)(wrapt) << 8)))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_CONTROL0(enable, minLod, maxLod) \
	((uint32_t)(((uint32_t)(enable) << NV40TCL_TEX_ENABLE_SHIFT) \
	          | (((uint32_t)(minLod) & 0xfffu) << NV40TCL_TEX_MINLOD_SHIFT) \
	          | (((uint32_t)(maxLod) & 0xfffu) << NV40TCL_TEX_MAXLOD_SHIFT)))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_CONTROL3(pitch) ((uint32_t)(pitch))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_FILTER(bias) ((uint32_t)(uint16_t)(bias))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_IMAGE_RECT(height, width) \
	((uint32_t)((uint32_t)(height) | ((uint32_t)(width) << 16)))
#define CELL_GCM_METHOD_DATA_VERTEX_TEXTURE_BORDER_COLOR(color) ((uint32_t)(color))

/* Vertex program: the load slot (sent twice to VERTEX_PROGRAM_LOAD), raw
 * instruction words, the start slot, the timeout (count in bits 0-15,
 * register budget in bits 16-31: 0x0020ffff for up to 32 temporaries). */
#define CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_LOAD(loadslot) ((uint32_t)(loadslot))
#define CELL_GCM_METHOD_DATA_VERTEX_PROGRAM(raw) ((uint32_t)(raw))
#define CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_START(start) ((uint32_t)(start))
#define CELL_GCM_METHOD_DATA_VERTEX_TIMEOUT(Count, RegisterCount) \
	((uint32_t)(((uint32_t)(RegisterCount) << 16) | (uint32_t)(Count)))
#define CELL_GCM_METHOD_DATA_VERTEX_PROGRAM_TIMEOUT(Count, RegisterCount) \
	CELL_GCM_METHOD_DATA_VERTEX_TIMEOUT(Count, RegisterCount)

/* Indexed draw: index buffer offset, format (type bits 4+, location bits
 * 0-3), one draw word per batch (count - 1 in bits 24-31, first index in
 * bits 0-23, at most 256 indices), begin/end primitive (0 ends). */
#define CELL_GCM_METHOD_DATA_INDEX_ARRAY_OFFSET(offset) ((uint32_t)(offset))
#define CELL_GCM_METHOD_DATA_INDEX_ARRAY_FORMAT(location, type) \
	((uint32_t)(((uint32_t)(type) << 4) | (uint32_t)(location)))
#define CELL_GCM_METHOD_DATA_BEGIN_END(mode) ((uint32_t)(mode))
#define CELL_GCM_METHOD_DATA_DRAW_INDEX_ARRAY(first, count) \
	((uint32_t)((((uint32_t)(count) - 1u) << 24) | (uint32_t)(first)))

/* Vertex constants: the first register to load, then the values' bits. */
#define CELL_GCM_METHOD_DATA_VERTEX_CONSTANT_LOAD(loadstart) ((uint32_t)(loadstart))
static inline uint32_t __ps3dk_gcm_md_float_bits(float value)
{
	union { float f; uint32_t u; } v;
	v.f = value;
	return v.u;
}
#define CELL_GCM_METHOD_DATA_VERTEX_CONSTANT(value) __ps3dk_gcm_md_float_bits(value)

#define CELL_GCM_METHOD_DATA_VERTEX_ATTRIB_INPUT_MASK(mask) ((uint32_t)(uint16_t)(mask))

/* ---- Method addresses (the platform SDK's CELL_GCM_METHOD_ADDRESS_*) -------
 * The method offset of each command the cellGcmSet* functions emit, as a
 * plain constant.  The same offsets the CELL_GCM_METHOD_HEADER_* builders
 * above pack into bits 2-12. */
#define CELL_GCM_METHOD_NOP                              0u
#define CELL_GCM_METHOD_DATA_INVALIDATE_VERTEX_FILE        0u
#define CELL_GCM_METHOD_ADDRESS_INVALIDATE_VERTEX_FILE     0x1714u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_DATA_ARRAY_FORMAT   0x1740u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_DATA_ARRAY_OFFSET   0x1680u
#define CELL_GCM_METHOD_ADDRESS_INDEX_ARRAY_OFFSET         0x181cu
#define CELL_GCM_METHOD_ADDRESS_DRAW_INDEX_ARRAY           0x1824u
#define CELL_GCM_METHOD_ADDRESS_BEGIN_END                  0x1808u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_OFFSET             0x1a00u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_ADDRESS            0x1a08u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_CONTROL0           0x1a0cu
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_CONTROL1           0x1a10u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_FILTER             0x1a14u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_IMAGE_RECT         0x1a18u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_BORDER_COLOR       0x1a1cu
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_CONTROL2           2816u
#define CELL_GCM_METHOD_ADDRESS_TEXTURE_CONTROL3           0x1840u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_OFFSET      2304u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_ADDRESS     2312u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_CONTROL0    2316u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_CONTROL3    2320u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_FILTER      2324u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_IMAGE_RECT  2328u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TEXTURE_BORDER_COLOR 2332u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_PROGRAM             2944u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_PROGRAM_START       0x1ea0u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_TIMEOUT             0x1ef8u
#define CELL_GCM_METHOD_ADDRESS_VERTEX_CONSTANT_LOAD       0x1efcu
#define CELL_GCM_METHOD_ADDRESS_VERTEX_ATTRIB_INPUT_MASK   0x1ff0u

#endif /* __PS3DK_CELL_GCM_METHOD_DATA_H__ */
