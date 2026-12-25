// A surface's rectangle copied to a framebuffer (present.hpp): a line copy for bgrx_8888,
// whose little-endian pixels are the surface's own 0x00RRGGBB; each pixel encoded for
// any other format, one instance of the loop per pixel size.
#include <algorithm>
#include <bit>
#include <cstring>
#include <vtr/canvas/present.hpp>

namespace vtr::canvas {

namespace {
// Stores the low `Bytes` bytes of `v` at `p`, least significant first.
template <unsigned Bytes>
void store(std::byte* p, std::uint32_t v) noexcept {
  if constexpr (std::endian::native == std::endian::little) {
    std::memcpy(p, &v, Bytes);
  } else {
    for (unsigned i = 0; i < Bytes; ++i)
      p[i] = static_cast<std::byte>(v >> (8 * i));
  }
}

// The first byte of the framebuffer's pixel (x, y), inside its size.
std::byte* pixel_at(const text_grid::framebuffer_view& to, std::int32_t x,
                    std::int32_t y) noexcept {
  return to.base +
         (std::size_t{static_cast<std::uint32_t>(y)} * to.stride + static_cast<std::uint32_t>(x)) *
             to.format.bytes;
}

template <unsigned Bytes>
void encode_lines(const surface& from, const rect& r,
                  const text_grid::framebuffer_view& to) noexcept {
  for (std::int32_t y = r.top; y < r.bottom(); ++y) {
    const std::uint32_t* src = from.line(static_cast<std::uint32_t>(y)) + r.left;
    std::byte* dst = pixel_at(to, r.left, y);
    for (std::int32_t x = 0; x < r.width; ++x, dst += Bytes) {
      const std::uint32_t c = src[x];
      store<Bytes>(
          dst, to.format.encode({static_cast<std::uint8_t>(c >> 16),
                                 static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c)}));
    }
  }
}
} // namespace

std::uint64_t present(const surface& from, const rect& area,
                      const text_grid::framebuffer_view& to) noexcept {
  if (!to.valid())
    return 0;
  // A surface's sides are at most max_side, so a larger framebuffer is cut to that first.
  const auto side = [](std::uint32_t v) {
    return static_cast<std::int32_t>(std::min(v, surface::max_side));
  };
  const rect r = area.intersect(from.bounds()).intersect({0, 0, side(to.width), side(to.height)});
  if (r.empty())
    return 0;
  if (to.format == text_grid::bgrx_8888 && std::endian::native == std::endian::little) {
    for (std::int32_t y = r.top; y < r.bottom(); ++y)
      std::memcpy(pixel_at(to, r.left, y), from.line(static_cast<std::uint32_t>(y)) + r.left,
                  static_cast<std::size_t>(r.width) * 4);
  } else {
    switch (to.format.bytes) {
    case 1:
      encode_lines<1>(from, r, to);
      break;
    case 2:
      encode_lines<2>(from, r, to);
      break;
    case 3:
      encode_lines<3>(from, r, to);
      break;
    default:
      encode_lines<4>(from, r, to);
      break;
    }
  }
  return std::uint64_t{static_cast<std::uint32_t>(r.width)} * static_cast<std::uint32_t>(r.height);
}

} // namespace vtr::canvas
