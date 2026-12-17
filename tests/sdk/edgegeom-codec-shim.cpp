// The functions of geom_core.h with plain names, for edgegeom-codec-test.py.
#include "geom_core.h"

extern "C" {

void geom_unpack(void *out, const uint8_t *in, uint32_t stride, uint32_t n, uint32_t format, uint32_t components,
                 const void *fixed, const int32_t *offsets)
{
    ps3dk_geom::unpack((vf *)out, in, stride, n, format, components, (const EdgeGeomAttributeFixedBlock *)fixed, offsets);
}

void geom_pack(uint8_t *out, uint32_t stride, uint32_t n, uint32_t format, uint32_t components, const void *in)
{
    ps3dk_geom::pack(out, stride, n, format, components, (const vf *)in);
}

void geom_decode_indexes(uint8_t *table, uint32_t num_indexes, uint8_t *limit)
{
    ps3dk_geom::decode_indexes(table, num_indexes, limit);
}

const void *geom_format(uint32_t rsx, uint32_t id)
{
    return rsx ? ps3dk_geom::rsx_format(id) : ps3dk_geom::spu_format(id);
}

void geom_skin(void *position, void *normal, void *tangent, void *binormal, uint32_t n, void *matrices, uint32_t count,
               uint32_t format, const uint8_t *influences, uint32_t single, uint32_t scaling)
{
    ps3dk_geom::prepare_matrices((vf *)matrices, count, format);
    ps3dk_geom::skin({ (vf *)position, (vf *)normal, (vf *)tangent, (vf *)binormal }, n, (const vf *)matrices, influences,
                     single, (ps3dk_geom::Scaling)scaling);
}

// SCREEN: scale, offset, low, high.
void geom_project(void *out, const void *positions, uint32_t n, const void *view, const void *world, const vf *screen, float samples)
{
    vf matrix[4];
    ps3dk_geom::multiply(matrix, (const vf *)view, (const vf *)world);
    ps3dk_geom::project((vf *)out, (const vf *)positions, n, matrix, { screen[0], screen[1], screen[2], screen[3], samples });
}

uint32_t geom_cull(uint8_t *indexes, uint32_t n, const void *projected, int32_t bias, int32_t clockwise, void *counts)
{
    return ps3dk_geom::cull(indexes, n, (const vf *)projected, bias, clockwise, (EdgeGeomCullingResults *)counts);
}

uint32_t geom_cull_hidden(void *table, const void *positions, uint32_t vertexes, const void *view, const void *occluders,
                          uint32_t count, uint8_t *indexes, uint32_t n)
{
    ps3dk_geom::hide((vf *)table, (const vf *)positions, vertexes, (const vf *)view, (const vf *)view,
                     (const vf (*)[4])occluders, count);
    return ps3dk_geom::cull_hidden(indexes, n, (const vf *)table, 0, nullptr);
}

}
