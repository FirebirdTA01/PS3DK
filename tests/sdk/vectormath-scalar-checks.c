/* vectormath-scalar: numeric checks of the scalar C headers, in both the
 * pointer and the by-value (_V) forms.  Built and run on the host by
 * vectormath-scalar-test.sh; compiled for the PPU and the SPU there too.
 * Defines vmscalar_c_checks(): returns the number of failed checks and adds
 * the number run to *ran. */
#include <math.h>
#include <stdio.h>
#include <scalar/c/vectormath_aos.h>
#include <scalar/c/vectormath_aos_v.h>

#define CHECK(cond, what) do { ++*ran; if (!(cond)) { ++bad; printf("FAIL c: %s\n", what); } } while (0)

int vmscalar_c_checks(int *ran)
{
    int bad = 0;
    VmathVector3 x, y, z, a, b, n;

    /* pointer forms */
    vmathV3MakeFromElems(&x, 1.0f, 0.0f, 0.0f);
    vmathV3MakeFromElems(&y, 0.0f, 1.0f, 0.0f);
    vmathV3Cross(&z, &x, &y);
    CHECK(vmathV3GetX(&z) == 0.0f && vmathV3GetY(&z) == 0.0f && vmathV3GetZ(&z) == 1.0f, "cross x,y = z");
    vmathV3MakeFromElems(&a, 1.0f, 2.0f, 3.0f);
    vmathV3MakeFromElems(&b, 4.0f, 5.0f, 6.0f);
    CHECK(vmathV3Dot(&a, &b) == 32.0f, "dot (1,2,3).(4,5,6) = 32");
    vmathV3MakeFromElems(&n, 3.0f, 4.0f, 12.0f);
    CHECK(vmathV3Length(&n) == 13.0f, "length (3,4,12) = 13");

    /* by-value forms: a quaternion rotation equals the matrix rotation */
    VmathVector3 axis = vmathV3Normalize_V(vmathV3MakeFromElems_V(1.0f, 2.0f, 3.0f));
    CHECK(fabsf(vmathV3Length_V(axis) - 1.0f) < 1e-6f, "normalize gives unit length");
    VmathVector3 v = vmathV3MakeFromElems_V(0.5f, -1.25f, 2.0f);
    VmathVector3 rq = vmathQRotate_V(vmathQMakeRotationAxis_V(0.7f, axis), v);
    VmathVector3 rm = vmathM3MulV3_V(vmathM3MakeRotationAxis_V(0.7f, axis), v);
    CHECK(fabsf(vmathV3GetX_V(rq) - vmathV3GetX_V(rm)) < 1e-5f &&
          fabsf(vmathV3GetY_V(rq) - vmathV3GetY_V(rm)) < 1e-5f &&
          fabsf(vmathV3GetZ_V(rq) - vmathV3GetZ_V(rm)) < 1e-5f, "quat rotate = matrix rotate");

    /* a rotation times its inverse is the identity */
    VmathMatrix4 r = vmathM4MakeRotationAxis_V(1.1f, axis);
    VmathMatrix4 p = vmathM4Mul_V(r, vmathM4Inverse_V(r));
    VmathMatrix4 id = vmathM4MakeIdentity_V();
    int close = 1;
    for (int c = 0; c < 4; ++c)
        for (int e = 0; e < 4; ++e)
            if (fabsf(vmathM4GetElem_V(p, c, e) - vmathM4GetElem_V(id, c, e)) > 1e-5f)
                close = 0;
    CHECK(close, "M * inverse(M) = identity");
    return bad;
}
