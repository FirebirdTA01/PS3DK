/*
 * scalar_kernels.cpp - pure scalar C++ baselines (-O2 -fno-tree-vectorize).
 */
#include "scalar_kernels.h"

#include <cmath>

void scalar_mat4_mul(const float *a, const float *b, float *out, int n)
{
    for (int i = 0; i < n; ++i) {
        const float *ma = a + i * 16;
        const float *mb = b + i * 16;
        float *mc = out + i * 16;
        for (int col = 0; col < 4; ++col) {
            const float b0 = mb[col * 4 + 0];
            const float b1 = mb[col * 4 + 1];
            const float b2 = mb[col * 4 + 2];
            const float b3 = mb[col * 4 + 3];
            for (int row = 0; row < 4; ++row) {
                mc[col * 4 + row] = ma[0 * 4 + row] * b0
                                  + ma[1 * 4 + row] * b1
                                  + ma[2 * 4 + row] * b2
                                  + ma[3 * 4 + row] * b3;
            }
        }
    }
}

void scalar_mat4_vec4(const float *m, const float *v, float *out, int n)
{
    for (int i = 0; i < n; ++i) {
        const float *ma = m + i * 16;
        const float vx = v[i * 4 + 0];
        const float vy = v[i * 4 + 1];
        const float vz = v[i * 4 + 2];
        const float vw = v[i * 4 + 3];
        float *ro = out + i * 4;
        ro[0] = ma[0] * vx + ma[4] * vy + ma[8]  * vz + ma[12] * vw;
        ro[1] = ma[1] * vx + ma[5] * vy + ma[9]  * vz + ma[13] * vw;
        ro[2] = ma[2] * vx + ma[6] * vy + ma[10] * vz + ma[14] * vw;
        ro[3] = ma[3] * vx + ma[7] * vy + ma[11] * vz + ma[15] * vw;
    }
}

void scalar_frustum_cull(const float *cx, const float *cy, const float *cz,
                         const float *r,
                         const float plane_nx[6], const float plane_ny[6],
                         const float plane_nz[6], const float plane_d[6],
                         uint32_t *vis_out, int n)
{
    for (int i = 0; i < n; ++i) {
        const float x = cx[i], y = cy[i], z = cz[i], rad = r[i];
        uint32_t vis = 0xFFFFFFFFu;
        for (int p = 0; p < 6; ++p) {
            float dist = plane_nx[p] * x + plane_ny[p] * y + plane_nz[p] * z + plane_d[p] + rad;
            if (dist < 0.0f) {
                vis = 0u;
                break;
            }
        }
        vis_out[i] = vis;
    }
}

void scalar_particles_step(float *px, float *py, float *pz,
                           float *vx, float *vy, float *vz,
                           float dt, float gx, float gy, float gz, int n)
{
    const float gxdt = gx * dt;
    const float gydt = gy * dt;
    const float gzdt = gz * dt;
    for (int i = 0; i < n; ++i) {
        px[i] += vx[i] * dt;
        py[i] += vy[i] * dt;
        pz[i] += vz[i] * dt;
        vx[i] += gxdt;
        vy[i] += gydt;
        vz[i] += gzdt;
    }
}

void scalar_sincos(const float *ang, float *s_out, float *c_out, int n)
{
    for (int i = 0; i < n; ++i) {
        const float a = ang[i];
        s_out[i] = std::sin(a);
        c_out[i] = std::cos(a);
    }
}

void scalar_normalize_vec3(const float *in4, float *out4, int n)
{
    for (int i = 0; i < n; ++i) {
        const float x = in4[i * 4 + 0];
        const float y = in4[i * 4 + 1];
        const float z = in4[i * 4 + 2];
        const float len = std::sqrt(x * x + y * y + z * z);
        out4[i * 4 + 0] = x / len;
        out4[i * 4 + 1] = y / len;
        out4[i * 4 + 2] = z / len;
        out4[i * 4 + 3] = 0.0f;
    }
}
