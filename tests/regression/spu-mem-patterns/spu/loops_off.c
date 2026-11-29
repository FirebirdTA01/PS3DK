/* The loops with loop-pattern distribution forced OFF (they stay loops). */
#pragma GCC optimize ("no-tree-loop-distribute-patterns")
#define MP_NAME(x) off_##x
#include "loops.inc"
