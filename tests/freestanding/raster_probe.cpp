// Compiled only in the freestanding profile: a shape and its sweep, which are in headers alone, on
// the preset's pointer width.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/raster/sweep.hpp>

namespace raster = vtr::raster;

// Lays a line, a dashed one and the area between them on gray pixels, `width` in a row.
bool raster_probe(std::span<const raster::place> one, std::span<const raster::place> other,
                  std::span<std::byte> memory, std::span<std::uint8_t> gray, int width);
bool raster_probe(std::span<const raster::place> one, std::span<const raster::place> other,
                  std::span<std::byte> memory, std::span<std::uint8_t> gray, int width) {
  const int height = static_cast<int>(gray.size()) / width;
  raster::shape shape(width, height, memory);
  shape.clip({1, 1, static_cast<float>(width) - 1, static_cast<float>(height) - 1});
  shape.stroke(one, 2.5f, raster::ends::round);
  shape.stroke(other, 1, raster::ends::flat, {4, 3});
  shape.between(one, other);
  return shape.bytes() <= memory.size() &&
         raster::each_pixel(shape, [&](int x, int y, float share) {
           gray[static_cast<std::size_t>(y * width + x)] = static_cast<std::uint8_t>(share * 255);
         });
}
