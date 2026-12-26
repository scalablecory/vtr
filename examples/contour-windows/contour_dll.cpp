// The DLL's bytes; contract in contour_dll.hpp. CMakeLists.txt says where the DLL is.
#include "contour_dll.hpp"

// #embed is of C23 and C++26, and clang 20 has it before.
#pragma clang diagnostic ignored "-Wc23-extensions"

namespace {
constexpr unsigned char bytes[] = {
#embed "contour_effect.dll"
};
} // namespace

std::span<const std::byte> contour_dll() { return std::as_bytes(std::span(bytes)); }
