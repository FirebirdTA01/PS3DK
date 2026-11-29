/* The loops with loop-pattern distribution forced ON (the compiler may turn
 * them into memcpy / memmove / memset calls). */
#pragma GCC optimize ("tree-loop-distribute-patterns")
#define MP_NAME(x) on_##x
#include "loops.inc"
