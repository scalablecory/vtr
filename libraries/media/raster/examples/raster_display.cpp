// A room's thermostat with a display of 160 x 120 pixels and no operating system: the last hours
// as a curve on a tinted area, the wanted temperature as a dashed line, and a gauge for the valve.
// The pixels are vtr::canvas's, which also has the letters and mixes colors as light is mixed.
// Here the picture goes out as SVG, a rectangle for each run of pixels.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <set>
#include <span>
#include <vtr/canvas/surface.hpp>
#include <vtr/canvas/text.hpp>
#include <vtr/raster/sweep.hpp>

namespace canvas = vtr::canvas;
namespace raster = vtr::raster;

constexpr int width = 160, height = 120;
constexpr canvas::color ground = 0x10161d, letters = 0xe8eef4, faint = 0x2a3542, warm = 0xff9d4a,
                        wanted = 0x8fa3b8;

// guide: paint
// Lays a shape's color on the display, and empties the shape for the next one.
bool paint(canvas::surface& on, raster::shape& of, canvas::color ink, float strength = 1) {
  const bool drawn = raster::each_pixel(of, [&](int x, int y, float share) {
    canvas::cover(on, x, y, ink, static_cast<unsigned>(share * strength * 255 + 0.5f));
  });
  of.clear();
  return drawn;
}
// guide: end

// Places on a circle, from `start` turns clockwise from the top, for `turns`.
std::array<raster::place, 13> arc(raster::place middle, float radius, float start, float turns) {
  std::array<raster::place, 13> out;
  for (std::size_t i = 0; i < out.size(); ++i) {
    const float angle = 6.2831853f * (start + turns * static_cast<float>(i) / 12);
    out[i] = {middle.across + radius * std::sin(angle), middle.down - radius * std::cos(angle)};
  }
  return out;
}

bool draw(canvas::surface& on) {
  // guide: chart
  // Room for shapes of up to 400 edges, fixed when the program is built.
  static std::byte memory[raster::bytes_for(width, height, 400)];
  raster::shape shape(width, height, memory);
  bool drawn = true;

  // The room's temperature every half an hour, 18 to 23 degrees: 11 pixels for each.
  constexpr float degrees[] = {18.4f, 18.2f, 18.3f, 19.2f, 20.6f, 21.6f, 21.9f,
                               21.5f, 20.9f, 20.8f, 21.2f, 21.6f, 21.4f};
  std::array<raster::place, std::size(degrees)> room;
  const auto down = [](float degree) { return 114 - 11 * (degree - 18); };
  for (std::size_t i = 0; i < room.size(); ++i)
    room[i] = {6 + 12 * static_cast<float>(i), down(degrees[i])};
  const raster::place floor[] = {{6, 118}, {150, 118}};
  shape.between(room, floor);
  drawn &= paint(on, shape, warm, 0.25f);
  const raster::place target[] = {{6, down(21)}, {150, down(21)}};
  shape.stroke(target, 1, raster::ends::flat, {4, 3});
  drawn &= paint(on, shape, wanted);
  shape.stroke(room, 2.5f, raster::ends::round);
  drawn &= paint(on, shape, warm);
  shape.stroke(std::span(room).last(1), 7, raster::ends::round); // one place: a dot
  drawn &= paint(on, shape, letters);
  // guide: end

  // guide: gauge
  // The valve is open to 40 %. The gauge goes three quarters around.
  constexpr raster::place middle{128, 28};
  shape.stroke(arc(middle, 19, 0.625f, 0.75f), 5, raster::ends::round);
  drawn &= paint(on, shape, faint);
  shape.stroke(arc(middle, 19, 0.625f, 0.75f * 0.4f), 5, raster::ends::round);
  drawn &= paint(on, shape, warm);
  // guide: end
  canvas::draw_text(on, 116, 20, "40%", letters);
  canvas::draw_text(on, 6, 8, "21.4°", letters, 2);
  return drawn;
}

int main() {
  static std::uint32_t pixels[width * height];
  canvas::surface display(pixels, width, height, width);
  canvas::fill(display, display.bounds(), ground);
  if (!draw(display))
    return 1;

  std::printf("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %d %d\" width=\"%d\" "
              "shape-rendering=\"crispEdges\">\n<rect width=\"%d\" height=\"%d\" "
              "fill=\"#%06x\"/>\n",
              width, height, 3 * width, width, height, unsigned{ground});
  for (const std::uint32_t ink : std::set(std::begin(pixels), std::end(pixels))) {
    if (ink == ground)
      continue;
    std::printf("<path stroke=\"#%06x\" d=\"", unsigned{ink});
    for (int y = 0; y < height; ++y)
      for (int x = 0, end; x < width; x = end) {
        for (end = x; end < width && display.at(end, y) == ink; ++end) {
        }
        if (end > x)
          std::printf("M%d %d.5h%d", x, y, end - x);
        else
          ++end;
      }
    std::puts("\"/>");
  }
  std::puts("</svg>");
}
