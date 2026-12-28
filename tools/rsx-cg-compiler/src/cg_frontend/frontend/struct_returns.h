#pragma once

#include <string>

#include "ast.h"

// Rewrites `return p;` in a helper, with p a struct parameter of the returned
// type, as `S r = p; return r;`, and so `return other(p);` and `return p.s;`.  The IR hands a struct result to the caller
// from a local of the helper, and the copy also loads the members of p that
// nothing has read yet.  Runs before semantic analysis.
void copyReturnedStructParameters(TranslationUnit& unit, const std::string& entryName);
