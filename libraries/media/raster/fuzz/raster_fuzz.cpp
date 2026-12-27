// Shapes made of any bytes. In one form the bytes are the numbers themselves, NaN, infinity and
// all: nothing may break, and each share is a share. In the other they are places in and around a
// small picture, and what the shape covers is compared with a slow count of it (plain_area.hpp, and
// for strokes raster_shares.hpp).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#include "../tests/raster_shares.hpp"
#include "plain_area.hpp"

namespace {
namespace raster = vtr::raster;

struct input {
  std::span<const std::uint8_t> left;

  std::uint8_t byte() {
    if (left.empty())
      return 0;
    const auto out = left.front();
    left = left.subspan(1);
    return out;
  }
  float number() {
    std::uint8_t bytes[4] = {byte(), byte(), byte(), byte()};
    float out;
    std::memcpy(&out, bytes, 4);
    return out;
  }
};

void must(bool held, const char* what) {
  if (held)
    return;
  std::fprintf(stderr, "raster_fuzz: %s\n", what);
  __builtin_trap();
}

// Draws it twice, once to count, into memory of exactly the bytes that it asked for.
template <class Draw>
std::vector<float> shares_of(int width, int height, Draw draw) {
  shares::drawn it(width, height, draw);
  must(it.of.fits(), "a shape has room in the bytes that it asked for");
  std::vector<float> out(static_cast<std::size_t>(width * height));
  must(raster::each_pixel(it.of,
                          [&](int x, int y, float share) {
                            must(x >= 0 && x < width && y >= 0 && y < height, "a pixel is outside");
                            must(share > 0 && share <= 1, "a share is above 0, to 1");
                            auto& at = out[static_cast<std::size_t>(y * width + x)];
                            must(at == 0, "a pixel comes once");
                            at = share;
                          }),
       "a shape that fits is drawn");
  return out;
}

void any_numbers(input in) {
  const int width = in.byte() % 48, height = in.byte() % 48;
  const auto kind = in.byte();
  const raster::window window{in.number(), in.number(), in.number(), in.number()};
  const float wide = in.number();
  const raster::dashes pattern{in.number(), in.number()};
  const std::size_t of_one = in.byte();
  shares::places one, other;
  while (!in.left.empty())
    (one.size() < of_one ? one : other).push_back({in.number(), in.number()});
  shares_of(width, height, [&](raster::shape& of) {
    if (kind & 1)
      of.clip(window);
    of.stroke(one, wide, kind & 2 ? raster::ends::round : raster::ends::flat,
              kind & 4 ? pattern : raster::dashes{});
    if (kind & 8)
      of.between(one, other);
  });
}

// How far two pictures are apart, for each pixel that an edge can go through.
void near(const std::vector<float>& is, const std::vector<float>& should, double allowed,
          const char* what) {
  double off = 0, lit = 0;
  for (std::size_t i = 0; i < is.size(); ++i) {
    off += std::fabs(double{is[i]} - double{should[i]});
    lit += is[i] > 0 || should[i] > 0;
  }
  if (off > allowed * (lit + 20))
    std::fprintf(stderr, "off by %.4f in %.0f pixels\n", off, lit);
  must(off <= allowed * (lit + 20), what);
}

void places_in_a_picture(input in) {
  constexpr int width = 24, height = 20;
  const auto kind = in.byte();
  const float wide = 0.5f + static_cast<float>(in.byte()) / 32;
  const auto place = [&in] {
    const float across = static_cast<float>(in.byte()) / 8 - 4;
    return raster::place{across, static_cast<float>(in.byte()) / 8 - 6};
  };
  shares::places one, other;
  const std::size_t of_one = 1 + kind % 6;
  while (!in.left.empty() && one.size() + other.size() < 12)
    (one.size() < of_one ? one : other).push_back(place());
  if (one.empty())
    return;
  const auto stroke = [&](raster::shape& of) { of.stroke(one, wide, raster::ends::round); };
  near(shares_of(width, height, stroke), shares::near_to(one, double{wide}, width, height, 6, 20),
       0.06, "a stroke is what is nearer than half its width");
  if (other.empty())
    return;
  const auto area = [&](raster::shape& of) { of.between(one, other); };
  near(shares_of(width, height, area), plain::inside(plain::around(one, other), width, height, 16),
       0.06, "an area is what its curves go around");
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || size > 1024)
    return 0;
  const input in{{data + 1, size - 1}};
  if (data[0] & 1)
    any_numbers(in);
  else
    places_in_a_picture(in);
  return 0;
}
