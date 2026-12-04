// vectormath-scalar: the two scalar C++ helpers, boolInVec and floatInVec,
// on their own and with the main header, in both include orders.
//   VMS_ORDER 1  <scalar/cpp/boolInVec.h> alone
//   VMS_ORDER 2  <scalar/cpp/floatInVec.h> alone
//   VMS_ORDER 3  both helpers, then <scalar/cpp/vectormath_aos.h>
//   VMS_ORDER 4  <scalar/cpp/vectormath_aos.h>, then both helpers
// Every order compiles under -Wall -Wextra -Werror (the helpers' copy is the
// implicit member-wise copy).  Built with VMS_RUN, main() checks copy
// construction, copy assignment, the compound assignments that copy through
// *this, and the bool/float conversions, and prints VMSHELPERS_OK <n>.
#if VMS_ORDER == 1
#include <scalar/cpp/boolInVec.h>
#elif VMS_ORDER == 2
#include <scalar/cpp/floatInVec.h>
#elif VMS_ORDER == 3
#include <scalar/cpp/boolInVec.h>
#include <scalar/cpp/floatInVec.h>
#include <scalar/cpp/vectormath_aos.h>
#elif VMS_ORDER == 4
#include <scalar/cpp/vectormath_aos.h>
#include <scalar/cpp/boolInVec.h>
#include <scalar/cpp/floatInVec.h>
#else
#error "set VMS_ORDER to 1..4"
#endif

using namespace Vectormath;

int vms_helper_checks(int *ran)
{
    int bad = 0;
#define CHECK(c) do { ++*ran; if (!(c)) ++bad; } while (0)
#if VMS_ORDER != 2
    {
        boolInVec t(true), f(false);
        boolInVec c1 = t;          // copy construction
        boolInVec c2(f);
        c2 = c1;                   // copy assignment
        CHECK(c1.getAsBool() && c2.getAsBool());
        c2 &= f;                   // compound assignment (copies through *this)
        CHECK(!c2.getAsBool());
        c2 |= t;
        CHECK(c2.getAsBool());
        c2 ^= t;
        CHECK(!c2.getAsBool());
    }
#endif
#if VMS_ORDER != 1
    {
        floatInVec a(2.5f);
        floatInVec b = a;          // copy construction
        floatInVec c(0.0f);
        c = b;                     // copy assignment
        CHECK(c.getAsFloat() == 2.5f);
        c *= floatInVec(2.0f);     // compound assignments (copy through *this)
        CHECK(c.getAsFloat() == 5.0f);
        c /= floatInVec(4.0f);
        CHECK(c.getAsFloat() == 1.25f);
        c += floatInVec(0.75f);
        c -= floatInVec(1.0f);
        CHECK(c.getAsFloat() == 1.0f);
        CHECK((a < floatInVec(3.0f)).getAsBool() && !(a > floatInVec(3.0f)).getAsBool());
        CHECK(floatInVec(boolInVec(true)).getAsFloat() == 1.0f);
    }
#endif
#undef CHECK
    return bad;
}

#ifdef VMS_RUN
#include <cstdio>
int main()
{
    int ran = 0;
    int bad = vms_helper_checks(&ran);
    if (bad == 0 && ran > 0) {
        std::printf("VMSHELPERS_OK %d\n", ran);
        return 0;
    }
    std::printf("VMSHELPERS_FAIL %d of %d\n", bad, ran);
    return 1;
}
#endif
