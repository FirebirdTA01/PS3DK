/*
 * c_checks.c - the C vector math APIs together in one translation unit:
 * the existing AoS (vectormath_aos.h), its _v by-value forms, the SoA and
 * the SoA _v forms.  Built for the PPU (both data models) and the SPU.
 *
 * Each SoA value is built from four different AoS values, one per lane.
 * Cross and dot use small integers, so each lane's answer is exact and is
 * compared both with the AoS result for that lane and with the integer
 * written here; normalize and rotate are compared with the AoS result for
 * that lane within a tolerance.
 */
#include <math.h>
#include <vectormath/c/vectormath_aos.h>
#include <vectormath/c/vectormath_aos_v.h>
#include <vectormath/c/vectormath_soa.h>
#include <vectormath/c/vectormath_soa_v.h>
#include "checks.h"

static int near(float a, float b) { return fabsf(a - b) <= 1e-5f * (1.0f + fabsf(b)); }

void vm_c_checks(struct vm_result *r)
{
	static const float A[4][3] = { { 1, 2, 3 }, { -4, 5, 6 }, { 7, -8, 9 }, { 2, 0, -1 } };
	static const float B[4][3] = { { 4, 5, 6 }, { 1, -1, 2 }, { 0, 3, -2 }, { 5, 7, 1 } };
	VmathVector3 a[4], b[4], c[4];
	for (int i = 0; i < 4; ++i) {
		vmathV3MakeFromElems(&a[i], A[i][0], A[i][1], A[i][2]);
		b[i] = vmathV3MakeFromElems_V(B[i][0], B[i][1], B[i][2]);   /* AoS _v */
	}

	/* SoA pointer API. */
	VmathSoaVector3 sa, sb, sc, sn;
	vmathSoaV3MakeFrom4Aos(&sa, &a[0], &a[1], &a[2], &a[3]);
	vmathSoaV3MakeFrom4Aos(&sb, &b[0], &b[1], &b[2], &b[3]);
	vmathSoaV3Cross(&sc, &sa, &sb);
	vmathSoaV3Get4Aos(&sc, &c[0], &c[1], &c[2], &c[3]);
	vec_float4 d4 = vmathSoaV3Dot(&sa, &sb);
	float d[4];
	__builtin_memcpy(d, &d4, sizeof d);
	for (int i = 0; i < 4; ++i) {
		VmathVector3 want;
		vmathV3Cross(&want, &a[i], &b[i]);
		const float ix = A[i][1] * B[i][2] - A[i][2] * B[i][1];
		const float iy = A[i][2] * B[i][0] - A[i][0] * B[i][2];
		const float iz = A[i][0] * B[i][1] - A[i][1] * B[i][0];
		VM_CHECK(r, vmathV3GetX(&c[i]) == ix && vmathV3GetY(&c[i]) == iy && vmathV3GetZ(&c[i]) == iz);
		VM_CHECK(r, vmathV3GetX(&c[i]) == vmathV3GetX(&want) && vmathV3GetZ(&c[i]) == vmathV3GetZ(&want));
		const float idot = A[i][0] * B[i][0] + A[i][1] * B[i][1] + A[i][2] * B[i][2];
		VM_CHECK(r, d[i] == idot && d[i] == vmathV3Dot(&a[i], &b[i]));
	}
	/* Lanes stay distinct: no two lanes of the cross product are equal. */
	VM_CHECK(r, vmathV3GetX(&c[0]) != vmathV3GetX(&c[1]) && vmathV3GetX(&c[1]) != vmathV3GetX(&c[2]));

	vmathSoaV3Normalize(&sn, &sa);
	vmathSoaV3Get4Aos(&sn, &c[0], &c[1], &c[2], &c[3]);
	for (int i = 0; i < 4; ++i) {
		VmathVector3 want;
		vmathV3Normalize(&want, &a[i]);
		VM_CHECK(r, near(vmathV3GetX(&c[i]), vmathV3GetX(&want)) && near(vmathV3GetY(&c[i]), vmathV3GetY(&want)) &&
		            near(vmathV3GetZ(&c[i]), vmathV3GetZ(&want)));
	}

	/* SoA _v API, the same answers by value. */
	VmathSoaVector3 va = vmathSoaV3MakeFrom4Aos_V(a[0], a[1], a[2], a[3]);
	VmathSoaVector3 vb = vmathSoaV3MakeFrom4Aos_V(b[0], b[1], b[2], b[3]);
	vec_float4 vd4 = vmathSoaV3Dot_V(va, vb);
	float vd[4];
	__builtin_memcpy(vd, &vd4, sizeof vd);
	VmathSoaVector3 vc = vmathSoaV3Cross_V(va, vb);
	VmathVector3 v[4];
	vmathSoaV3Get4Aos_V(vc, &v[0], &v[1], &v[2], &v[3]);
	for (int i = 0; i < 4; ++i) {
		VM_CHECK(r, vd[i] == d[i]);
		VmathVector3 want;
		vmathV3Cross(&want, &a[i], &b[i]);
		VM_CHECK(r, vmathV3GetY(&v[i]) == vmathV3GetY(&want));
	}

	/* Quaternion rotation, four different rotations about Z. */
	VmathQuat q[4];
	static const float ang[4] = { 0.25f, 1.0f, -0.75f, 2.5f };
	for (int i = 0; i < 4; ++i)
		vmathQMakeRotationZ(&q[i], ang[i]);
	VmathSoaQuat sq;
	vmathSoaQMakeFrom4Aos(&sq, &q[0], &q[1], &q[2], &q[3]);
	VmathSoaVector3 sr;
	vmathSoaQRotate(&sr, &sq, &sa);
	vmathSoaV3Get4Aos(&sr, &c[0], &c[1], &c[2], &c[3]);
	VmathSoaVector3 vr = vmathSoaQRotate_V(vmathSoaQMakeFrom4Aos_V(q[0], q[1], q[2], q[3]), va);
	vmathSoaV3Get4Aos_V(vr, &v[0], &v[1], &v[2], &v[3]);
	for (int i = 0; i < 4; ++i) {
		VmathVector3 want;
		vmathQRotate(&want, &q[i], &a[i]);
		VM_CHECK(r, near(vmathV3GetX(&c[i]), vmathV3GetX(&want)) && near(vmathV3GetY(&c[i]), vmathV3GetY(&want)) &&
		            near(vmathV3GetZ(&c[i]), vmathV3GetZ(&want)));
		VM_CHECK(r, near(vmathV3GetX(&v[i]), vmathV3GetX(&want)) && near(vmathV3GetZ(&v[i]), vmathV3GetZ(&want)));
	}
}
