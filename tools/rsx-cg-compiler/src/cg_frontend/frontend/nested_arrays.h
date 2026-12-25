#pragma once

#include <string>
#include <vector>

#include "ast.h"

struct NestedArrayError
{
    SourceLocation loc;
    std::string message;
};

// Rewrites two- and more-dimensional arrays of inputs and uniforms as one
// flat array: `float4 v[2][3]` becomes six elements (TypeNode::innerSizes
// keeps {3} for the element names) and `v[i][j]` becomes `v[i * 3 + j]`.
// Runs once, between semantic analysis and the IR.  Everything after it, slots
// and registers included, then treats them like any other array, which is what
// the established compiler's parameter table shows (one entry per `v[i][j]`).
// Uses that do not name one element are reported.  Local arrays are rewritten
// too, unless such a use exists: the IR tracks their rows as separate arrays.
std::vector<NestedArrayError> flattenNestedArrays(TranslationUnit& unit, FunctionDecl* entry);
