// contour_effect.dll as contour.exe carries it: what is installed is a part of the program, and
// not a file beside it that another program could have changed.
#pragma once
#include <cstddef>
#include <span>

[[nodiscard]] std::span<const std::byte> contour_dll();
