// vectormath-scalar: numeric checks of the scalar C++ headers
// (<scalar/cpp/vectormath_aos.h>, namespace Vectormath::Aos), the same
// identities as the C checks.  Defines vmscalar_cpp_checks().
#include <cmath>
#include <cstdio>
#include <scalar/cpp/vectormath_aos.h>

using namespace Vectormath::Aos;

#define CHECK(cond, what) do { ++*ran; if (!(cond)) { ++bad; std::printf("FAIL c++: %s\n", what); } } while (0)

extern "C" int vmscalar_cpp_checks(int *ran)
{
    int bad = 0;
    const Vector3 z = cross(Vector3::xAxis(), Vector3::yAxis());
    CHECK(z.getX() == 0.0f && z.getY() == 0.0f && z.getZ() == 1.0f, "cross x,y = z");
    CHECK(dot(Vector3(1.0f, 2.0f, 3.0f), Vector3(4.0f, 5.0f, 6.0f)) == 32.0f, "dot (1,2,3).(4,5,6) = 32");
    CHECK(length(Vector3(3.0f, 4.0f, 12.0f)) == 13.0f, "length (3,4,12) = 13");

    const Vector3 axis = normalize(Vector3(1.0f, 2.0f, 3.0f));
    CHECK(std::fabs(length(axis) - 1.0f) < 1e-6f, "normalize gives unit length");
    const Vector3 v(0.5f, -1.25f, 2.0f);
    const Vector3 rq = rotate(Quat::rotation(0.7f, axis), v);
    const Vector3 rm = Matrix3::rotation(0.7f, axis) * v;
    CHECK(std::fabs(rq.getX() - rm.getX()) < 1e-5f && std::fabs(rq.getY() - rm.getY()) < 1e-5f &&
          std::fabs(rq.getZ() - rm.getZ()) < 1e-5f, "quat rotate = matrix rotate");

    const Matrix4 r = Matrix4::rotation(1.1f, axis);
    const Matrix4 p = r * inverse(r);
    const Matrix4 id = Matrix4::identity();
    bool close = true;
    for (int c = 0; c < 4; ++c)
        for (int e = 0; e < 4; ++e)
            if (std::fabs(p.getElem(c, e) - id.getElem(c, e)) > 1e-5f)
                close = false;
    CHECK(close, "M * inverse(M) = identity");

    // copies behave (the C++ classes use the implicit copy)
    Vector3 c1 = v;
    Vector3 c2;
    c2 = c1;
    CHECK(c2.getX() == 0.5f && c2.getY() == -1.25f && c2.getZ() == 2.0f, "copy and assignment");
    return bad;
}
