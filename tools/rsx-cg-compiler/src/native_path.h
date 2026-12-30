#pragma once

#include <filesystem>
#include <string>

namespace rsx_cg
{
#ifdef __MINGW32__
std::filesystem::path nativePath(const std::string& name);
std::string nativeName(const std::filesystem::path& path);
#else
inline std::filesystem::path nativePath(const std::string& name) { return name; }
inline std::string nativeName(const std::filesystem::path& path) { return path.string(); }
#endif
}
