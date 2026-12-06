/*
 * scalar_kernels.h - scalar C++ reference loops compiled with -fno-tree-vectorize.
 */
#ifndef HELLO_VECTORMATH_BENCH_SCALAR_H
#define HELLO_VECTORMATH_BENCH_SCALAR_H

#include <cstdint>

void scalar_mat4_mul(const float *a, const float *b, float *out, int n);
void scalar_mat4_vec4(const float *m, const float *v, float *out, int n);
void scalar_frustum_cull(const float *cx, const float *cy, const float *cz,
                         const float *r,
                         const float plane_nx[6], const float plane_ny[6],
                         const float plane_nz[6], const float plane_d[6],
                         uint32_t *vis_out, int n);
void scalar_particles_step(float *px, float *py, float *pz,
                           float *vx, float *vy, float *vz,
                           float dt, float gx, float gy, float gz, int n);
void scalar_sincos(const float *ang, float *s_out, float *c_out, int n);
void scalar_normalize_vec3(const float *in4, float *out4, int n);

#endif /* HELLO_VECTORMATH_BENCH_SCALAR_H */
