#pragma once
// Names of OUTPUT semantics.  The established compiler accepts DEPR for DEPTH,
// PSIZ for PSIZE and, on a vertex output, TEX<N> for TEXCOORD<N>.  Every place
// that turns an output name into a register or a container resource asks here
// first, so the other names live in one place.  The written name is not
// changed: the container record keeps the spelling of the source.
//
// A fragment output spelled TEX<N> never gets this far: the semantic tables of
// the front end refuse it.

#include <string>

#include "ir.h"

namespace rsx_cg {

inline std::string canonicalOutputSemanticName(const std::string& name)
{
    if (name == "DEPR") return "DEPTH";
    if (name == "PSIZ") return "PSIZE";
    if (name == "TEX")  return "TEXCOORD";
    return name;
}

// True when `store` writes an `inout` parameter of the entry point.  Such a
// write carries no field name, like the write of a return value.
template <typename Function, typename Instruction>
bool storesInOutParameter(const Function& entry, const Instruction& store)
{
    for (const auto& p : entry.parameters)
        if (p.storage == StorageQualifier::InOut &&
            p.semanticName == store.semanticName &&
            p.semanticIndex == store.semanticIndex)
            return true;
    return false;
}

}  // namespace rsx_cg
