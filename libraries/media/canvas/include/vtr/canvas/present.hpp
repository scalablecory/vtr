// A surface's pixels copied to a framebuffer (<vtr/text_grid/pixel.hpp>'s
// `framebuffer_view`), in its pixel format: the surface is drawn in RAM, where blending can
// read it, and only the rectangles that changed are presented, written once each, so the
// framebuffer is never read (a GOP framebuffer is uncached or write-combined, and reading
// it is slow). QEMU's 0x00RRGGBB layout (`bgrx_8888`) is a copy of each line; any other
// valid format encodes each pixel. Declared here, defined in src/present.cpp.
#pragma once

#include <vtr/canvas/surface.hpp>
#include <vtr/text_grid/pixel.hpp>

namespace vtr::canvas {

// Copies `area` of `from` (clipped to its bounds and to the framebuffer's size) to the same
// place in `to`; a view that is not valid() is left alone. The surface's pixel (x, y) is the
// framebuffer's (x, y). Returns the pixels written.
std::uint64_t present(const surface& from, const rect& area,
                      const text_grid::framebuffer_view& to) noexcept;

} // namespace vtr::canvas
