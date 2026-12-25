/* The loops on the SPU.  The exit status is the mask of the wrong ones. */
#include "../loops.h"

int main(void)
{
    return (int)vect_kept_run();
}
