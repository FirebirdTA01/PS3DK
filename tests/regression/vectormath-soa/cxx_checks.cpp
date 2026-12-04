/*
 * cxx_checks.cpp - the C++ vector math: AoS and SoA together (the SoA
 * header includes the AoS one), built for the PPU (both data models) and
 * the SPU.
 *
 * Lane checks as in c_checks.c, plus copy construction and copy assignment
 * of boolInVec, floatInVec, Vector3, Vector4, Point3 and Quat with distinct
 * values in every lane: these classes now use the implicit copy.
 */
#include <math.h>
#include <vectormath/cpp/vectormath_soa.h>
#include "checks.h"

using namespace Vectormath;

static bool near(float a, float b) { return fabsf(a - b) <= 1e-5f * (1.0f + fabsf(b)); }

extern "C" void vm_cxx_checks(struct vm_result *r)
{
	static const float A[4][3] = { { 1, 2, 3 }, { -4, 5, 6 }, { 7, -8, 9 }, { 2, 0, -1 } };
	static const float B[4][3] = { { 4, 5, 6 }, { 1, -1, 2 }, { 0, 3, -2 }, { 5, 7, 1 } };
	Aos::Vector3 a[4], b[4], c[4];
	for (int i = 0; i < 4; ++i) {
		a[i] = Aos::Vector3(A[i][0], A[i][1], A[i][2]);
		b[i] = Aos::Vector3(B[i][0], B[i][1], B[i][2]);
	}

	const Soa::Vector3 sa(a[0], a[1], a[2], a[3]), sb(b[0], b[1], b[2], b[3]);
	cross(sa, sb).get4Aos(c[0], c[1], c[2], c[3]);
	const vec_float4 d4 = dot(sa, sb);
	float d[4];
	__builtin_memcpy(d, &d4, sizeof d);
	for (int i = 0; i < 4; ++i) {
		const Aos::Vector3 want = cross(a[i], b[i]);
		const float ix = A[i][1] * B[i][2] - A[i][2] * B[i][1];
		VM_CHECK(r, c[i].getX() == ix && c[i].getX() == want.getX() && c[i].getY() == want.getY() &&
		            c[i].getZ() == want.getZ());
		const float idot = A[i][0] * B[i][0] + A[i][1] * B[i][1] + A[i][2] * B[i][2];
		VM_CHECK(r, d[i] == idot && d[i] == dot(a[i], b[i]));
	}
	VM_CHECK(r, c[0].getX() != c[1].getX() && c[1].getX() != c[2].getX());

	normalize(sa).get4Aos(c[0], c[1], c[2], c[3]);
	for (int i = 0; i < 4; ++i) {
		const Aos::Vector3 want = normalize(a[i]);
		VM_CHECK(r, near(c[i].getX(), want.getX()) && near(c[i].getY(), want.getY()) && near(c[i].getZ(), want.getZ()));
	}

	static const float ang[4] = { 0.25f, 1.0f, -0.75f, 2.5f };
	Aos::Quat q[4];
	for (int i = 0; i < 4; ++i)
		q[i] = Aos::Quat::rotationZ(ang[i]);
	rotate(Soa::Quat(q[0], q[1], q[2], q[3]), sa).get4Aos(c[0], c[1], c[2], c[3]);
	for (int i = 0; i < 4; ++i) {
		const Aos::Vector3 want = rotate(q[i], a[i]);
		VM_CHECK(r, near(c[i].getX(), want.getX()) && near(c[i].getY(), want.getY()) && near(c[i].getZ(), want.getZ()));
	}

	/* Copy construction and copy assignment, distinct values per lane. */
	const Aos::Vector3 v3(1.5f, -2.5f, 3.25f);
	Aos::Vector3 v3c(v3), v3a(0.0f);
	v3a = v3;
	VM_CHECK(r, v3c.getX() == 1.5f && v3c.getY() == -2.5f && v3c.getZ() == 3.25f);
	VM_CHECK(r, v3a.getX() == 1.5f && v3a.getY() == -2.5f && v3a.getZ() == 3.25f);

	const Aos::Vector4 v4(1.0f, 2.0f, -3.0f, 4.5f);
	Aos::Vector4 v4c(v4), v4a(0.0f);
	v4a = v4;
	VM_CHECK(r, v4c.getX() == 1.0f && v4c.getY() == 2.0f && v4c.getZ() == -3.0f && v4c.getW() == 4.5f);
	VM_CHECK(r, v4a.getX() == 1.0f && v4a.getY() == 2.0f && v4a.getZ() == -3.0f && v4a.getW() == 4.5f);

	const Aos::Point3 p3(-7.0f, 8.0f, 0.5f);
	Aos::Point3 p3c(p3), p3a(0.0f);
	p3a = p3;
	VM_CHECK(r, p3c.getX() == -7.0f && p3c.getY() == 8.0f && p3c.getZ() == 0.5f);
	VM_CHECK(r, p3a.getX() == -7.0f && p3a.getY() == 8.0f && p3a.getZ() == 0.5f);

	const Aos::Quat qq(0.1f, -0.2f, 0.3f, 0.9f);
	Aos::Quat qc(qq), qa(0.0f);
	qa = qq;
	VM_CHECK(r, qc.getX() == 0.1f && qc.getY() == -0.2f && qc.getZ() == 0.3f && qc.getW() == 0.9f);
	VM_CHECK(r, qa.getX() == 0.1f && qa.getY() == -0.2f && qa.getZ() == 0.3f && qa.getW() == 0.9f);

	const floatInVec f(v4.get128(), 2);   /* lane 2 of v4: -3.0 */
	floatInVec fc(f), fa(0.0f);
	fa = f;
	VM_CHECK(r, (float)fc == -3.0f && (float)fa == -3.0f);

	const boolInVec bt(true), bf(false);
	boolInVec bc(bt), ba(false);
	ba = bt;
	VM_CHECK(r, (bool)bc && (bool)ba && !(bool)bf);
	ba = bf;
	VM_CHECK(r, !(bool)ba);
}
