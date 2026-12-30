#include "native_path.h"

#ifdef __MINGW32__
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsx_cg
{
// argv and narrow file streams use the Windows ANSI code page. MinGW's
// filesystem instead assumes UTF-8, so cross that boundary as UTF-16.
std::filesystem::path nativePath(const std::string& name)
{
    if (name.empty()) return {};
    const int size = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS,
                                         name.data(), int(name.size()), nullptr, 0);
    std::wstring wide(size, 0);
    if (!size || !MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS,
                                      name.data(), int(name.size()), wide.data(), size))
        throw std::runtime_error("cannot decode file name: " + name);
    return wide;
}

std::string nativeName(const std::filesystem::path& path)
{
    if (path.empty()) return {};
    const auto& wide = path.native();
    const int size = WideCharToMultiByte(CP_ACP, 0, wide.data(), int(wide.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string result(size, 0);
    if (!size || !WideCharToMultiByte(CP_ACP, 0, wide.data(), int(wide.size()),
                                      result.data(), size, nullptr, nullptr))
        throw std::runtime_error("cannot encode file name");
    return result;
}
}
#endif
