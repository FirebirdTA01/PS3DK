#pragma once

#include "ast.h"
#include "types.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace rsxcg
{

enum class TypedTexVariant : uint8_t
{
    Base = 0,
    Proj,
    Bias,
    Lod
};

inline constexpr uint8_t kTexPrefixF = 1u << 0;
inline constexpr uint8_t kTexPrefixH = 1u << 1;
inline constexpr uint8_t kTexPrefixX = 1u << 2;
inline constexpr uint8_t kTexPrefixFH = kTexPrefixF | kTexPrefixH;
inline constexpr uint8_t kTexPrefixAll = kTexPrefixF | kTexPrefixH | kTexPrefixX;

inline constexpr uint8_t kTexW1 = 1u << 0;
inline constexpr uint8_t kTexW2 = 1u << 1;
inline constexpr uint8_t kTexW3 = 1u << 2;
inline constexpr uint8_t kTexW4 = 1u << 3;
inline constexpr uint8_t kTexW1to4 = kTexW1 | kTexW2 | kTexW3 | kTexW4;

struct TypedTexFamilySpec
{
    const char* targetName;
    BaseType samplerBase;
    TypedTexVariant variant;
    uint8_t prefixMask;
    uint8_t fpOnlyPrefixMask;
    uint8_t widthMask;
    uint8_t coordWidthMask;
};

// Single table driving overload registration, FP-only stage validation, IR op
// dispatch, and FX12 precision selection for all 140 typed texture built-ins
// (40 existing f/h base + 100 FP-only forms: 20 x base, 60 f/h/x proj, 20 h
// bias/lod), matching the established compiler's measured FP overload matrix.
inline constexpr TypedTexFamilySpec kTypedTexFamilies[] = {
    // Base fetches (TEX): f/h/x1..4
    {"1D",   BaseType::Sampler1D,   TypedTexVariant::Base, kTexPrefixAll, kTexPrefixX,   kTexW1to4, kTexW1 | kTexW2},
    {"2D",   BaseType::Sampler2D,   TypedTexVariant::Base, kTexPrefixAll, kTexPrefixX,   kTexW1to4, kTexW2 | kTexW3},
    {"3D",   BaseType::Sampler3D,   TypedTexVariant::Base, kTexPrefixAll, kTexPrefixX,   kTexW1to4, kTexW3},
    {"CUBE", BaseType::SamplerCube, TypedTexVariant::Base, kTexPrefixAll, kTexPrefixX,   kTexW1to4, kTexW3},
    {"RECT", BaseType::SamplerRect, TypedTexVariant::Base, kTexPrefixAll, kTexPrefixX,   kTexW1to4, kTexW2},

    // Projective fetches (TXP): f/h/x1..4 (FP-only)
    {"1D",   BaseType::Sampler1D,   TypedTexVariant::Proj, kTexPrefixAll, kTexPrefixAll, kTexW1to4, kTexW2 | kTexW3},
    {"2D",   BaseType::Sampler2D,   TypedTexVariant::Proj, kTexPrefixAll, kTexPrefixAll, kTexW1to4, kTexW3 | kTexW4},
    {"3D",   BaseType::Sampler3D,   TypedTexVariant::Proj, kTexPrefixAll, kTexPrefixAll, kTexW1to4, kTexW4},
    {"CUBE", BaseType::SamplerCube, TypedTexVariant::Proj, kTexPrefixAll, kTexPrefixAll, kTexW1to4, kTexW4},
    {"RECT", BaseType::SamplerRect, TypedTexVariant::Proj, kTexPrefixAll, kTexPrefixAll, kTexW1to4, kTexW3},

    // Bias fetches (TXB): h1..4 for 2D/3D, h4 only for CUBE/RECT (FP-only)
    {"2D",   BaseType::Sampler2D,   TypedTexVariant::Bias, kTexPrefixH,   kTexPrefixH,   kTexW1to4, kTexW4},
    {"3D",   BaseType::Sampler3D,   TypedTexVariant::Bias, kTexPrefixH,   kTexPrefixH,   kTexW1to4, kTexW4},
    {"CUBE", BaseType::SamplerCube, TypedTexVariant::Bias, kTexPrefixH,   kTexPrefixH,   kTexW4,    kTexW4},
    {"RECT", BaseType::SamplerRect, TypedTexVariant::Bias, kTexPrefixH,   kTexPrefixH,   kTexW4,    kTexW4},

    // LOD fetches (TXL): h1..4 for 2D/3D, h4 only for CUBE/RECT (FP-only)
    {"2D",   BaseType::Sampler2D,   TypedTexVariant::Lod,  kTexPrefixH,   kTexPrefixH,   kTexW1to4, kTexW4},
    {"3D",   BaseType::Sampler3D,   TypedTexVariant::Lod,  kTexPrefixH,   kTexPrefixH,   kTexW1to4, kTexW4},
    {"CUBE", BaseType::SamplerCube, TypedTexVariant::Lod,  kTexPrefixH,   kTexPrefixH,   kTexW4,    kTexW4},
    {"RECT", BaseType::SamplerRect, TypedTexVariant::Lod,  kTexPrefixH,   kTexPrefixH,   kTexW4,    kTexW4},
};

inline const char* typedTexVariantSuffix(TypedTexVariant variant)
{
    switch (variant)
    {
    case TypedTexVariant::Base: return "";
    case TypedTexVariant::Proj: return "proj";
    case TypedTexVariant::Bias: return "bias";
    case TypedTexVariant::Lod:  return "lod";
    }
    return "";
}

struct TypedTexInfo
{
    ScalarKind scalarKind;
    BaseType samplerBase;
    TypedTexVariant variant;
    int retWidth;
    bool fpOnly;
    bool fixedPrecision;
};

inline std::optional<TypedTexInfo> lookupTypedTexture(std::string_view name)
{
    if (name.size() < 7) return std::nullopt;
    uint8_t prefixBit = 0;
    ScalarKind sk = ScalarKind::Float;
    switch (name[0])
    {
    case 'f': prefixBit = kTexPrefixF; sk = ScalarKind::Float; break;
    case 'h': prefixBit = kTexPrefixH; sk = ScalarKind::Half;  break;
    case 'x': prefixBit = kTexPrefixX; sk = ScalarKind::Fixed; break;
    default:  return std::nullopt;
    }
    if (name[1] < '1' || name[1] > '4') return std::nullopt;
    const int retWidth = name[1] - '0';
    const uint8_t widthBit = static_cast<uint8_t>(1u << (retWidth - 1));
    if (name.substr(2, 3) != "tex") return std::nullopt;

    std::string_view rest = name.substr(5);
    TypedTexVariant variant = TypedTexVariant::Base;
    if (rest.size() > 4 && rest.substr(rest.size() - 4) == "proj")
    {
        variant = TypedTexVariant::Proj;
        rest = rest.substr(0, rest.size() - 4);
    }
    else if (rest.size() > 4 && rest.substr(rest.size() - 4) == "bias")
    {
        variant = TypedTexVariant::Bias;
        rest = rest.substr(0, rest.size() - 4);
    }
    else if (rest.size() > 3 && rest.substr(rest.size() - 3) == "lod")
    {
        variant = TypedTexVariant::Lod;
        rest = rest.substr(0, rest.size() - 3);
    }

    for (const TypedTexFamilySpec& spec : kTypedTexFamilies)
    {
        if (spec.variant != variant) continue;
        if (rest != spec.targetName) continue;
        if (!(spec.prefixMask & prefixBit)) return std::nullopt;
        if (!(spec.widthMask & widthBit)) return std::nullopt;
        return TypedTexInfo{
            sk,
            spec.samplerBase,
            variant,
            retWidth,
            (spec.fpOnlyPrefixMask & prefixBit) != 0,
            prefixBit == kTexPrefixX
        };
    }
    return std::nullopt;
}

} // namespace rsxcg
