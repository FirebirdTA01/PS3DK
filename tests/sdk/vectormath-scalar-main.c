/* vectormath-scalar: runs the C and C++ checks; prints
 * VMSCALAR_OK c=<n> c++=<n> or VMSCALAR_FAIL. */
#include <stdio.h>

int vmscalar_c_checks(int *ran);
int vmscalar_cpp_checks(int *ran);

int main(void)
{
    int ran_c = 0, ran_cpp = 0;
    int bad = vmscalar_c_checks(&ran_c) + vmscalar_cpp_checks(&ran_cpp);
    if (bad == 0 && ran_c > 0 && ran_cpp > 0) {
        printf("VMSCALAR_OK c=%d c++=%d\n", ran_c, ran_cpp);
        return 0;
    }
    printf("VMSCALAR_FAIL %d of %d\n", bad, ran_c + ran_cpp);
    return 1;
}
