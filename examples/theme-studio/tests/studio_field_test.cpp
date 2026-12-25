// The field of colors (studio/field.hpp): no edge that an eye finds, inside what the screen has,
// and every sRGB color reachable from the knob and the sliders.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

#include <vtr/color/format.hpp>
#include <vtr/testing/testing.hpp>

#include "../studio/field.hpp"

namespace {
namespace color = vtr::color;
namespace theme = vtr::theme;
using studio::color_field;
using studio::screen;

constexpr int wide = color_field::wide, high = color_field::high;
using lab = std::array<double, 3>;

double apart(const lab& a, const lab& b) {
  return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// The pixels as Oklab.
std::vector<lab> drawn(color_field& field, screen on, double strength) {
  std::vector<std::uint8_t> pixels(wide * high * 4);
  field.draw(on, strength, 1, pixels);
  std::vector<lab> out;
  const auto add = [&]<class Space>(Space, std::size_t at) {
    const color::color<Space, double> read{pixels[at] / 255.0, pixels[at + 1] / 255.0,
                                           pixels[at + 2] / 255.0};
    const auto seen = color::convert<color::oklab>(read);
    out.push_back({seen[0], seen[1], seen[2]});
  };
  for (std::size_t at = 0; at < pixels.size(); at += 4)
    on == screen::srgb ? add(color::srgb{}, at) : add(color::display_p3{}, at);
  return out;
}

struct roughness {
  double step = 0, bend = 0; // the largest first and second differences along a row
};
roughness roughest(const std::vector<lab>& pixels) {
  roughness out;
  for (int y = 0; y < high; ++y)
    for (int x = 0; x < wide; ++x) {
      const auto at = [&](int column) { return pixels[y * wide + (column + wide) % wide]; };
      const lab before = at(x - 1), here = at(x), after = at(x + 1);
      out.step = std::max(out.step, apart(here, after));
      lab middle{};
      for (int i = 0; i < 3; ++i)
        middle[i] = (before[i] + after[i]) / 2;
      out.bend = std::max(out.bend, 2 * apart(here, middle));
    }
  return out;
}
} // namespace

// A column is 1.4 px of the page at its widest. sRGB's own limit has a step of 0.05 beside pure
// blue, which a person saw as an edge.
TEST_CASE("field: no row has an edge, on either screen and at any strength") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : {screen::srgb, screen::p3})
    for (const double strength : {1.0, 0.75, 0.5, 0.25}) {
      const roughness found = roughest(drawn(*field, on, strength));
      CHECK(found.step < 0.014);
      CHECK(found.bend < 0.012); // 0.007 of it is the rounding to 8 bits
    }
}

TEST_CASE("field: it is as vivid as the screen, blue too") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : {screen::srgb, screen::p3}) {
    double sum = 0, most = 0, bluest = 0;
    int places = 0;
    for (int y = 0; y < high; ++y)
      for (int x = 0; x < wide; x += 5) {
        const double lightness = color_field::lightness_at((y + 0.5) / high);
        const double hue = color_field::hue_at((x + 0.5) / wide);
        const double limit = color_field::limit(on, lightness, hue);
        const double edge = field->edge(on, lightness, hue);
        CHECK(edge <= limit + 0.002); // between two samples it is a straight line
        sum += edge / limit;
        ++places;
        if (hue > 255 && hue < 275) {
          most = std::max(most, limit);
          bluest = std::max(bluest, edge);
        }
      }
    CHECK(sum / places > 0.84);
    CHECK(bluest > 0.9 * most);
  }
}

TEST_CASE("field: a place and its hue lead to each other, and the hues only rise") {
  double before = -1;
  for (int i = 0; i <= 720; ++i) {
    const double x = color_field::place_of(i / 2.0);
    CHECK(x > before);
    before = x;
    CHECK(std::abs(color_field::hue_at(x) - i / 2.0) < 1e-6);
  }
  CHECK(std::abs(color_field::place_of(0)) < 1e-12);
  CHECK(std::abs(color_field::place_of(360) - 1) < 1e-12);
}

TEST_CASE("field: the spot of a color gives the color back, to the bit") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : {screen::srgb, screen::p3}) {
    int others = 0;
    const auto look = [&](std::uint32_t code) {
      const auto spot = field->spot_of(on, theme::tone_of(theme::hex(code)));
      others += color_field::nearest(field->color_at(on, spot)).code != code;
    };
    for (const std::uint32_t code :
         {0x0000ffu, 0x0000feu, 0x0100ffu, 0x0001ffu, 0xff0000u, 0x00ff00u, 0xffff00u, 0x00ffffu,
          0xff00ffu, 0x000000u, 0xffffffu, 0x808080u, 0x010101u, 0xfefeffu})
      look(code);
    for (std::uint32_t code = 0; code < 0x1000000; code += 4099)
      look(code);
    CHECK_EQ(others, 0);
  }
}

// The steps are those of the page's sliders with Shift: 0.1 of a degree and of a percent.
TEST_CASE("field: the sliders reach pure blue and what is beside it") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : {screen::srgb, screen::p3})
    for (const std::uint32_t code : {0x0000ffu, 0x0000fau, 0x0505ffu}) {
      const theme::tone wanted = theme::tone_of(theme::hex(code));
      const double hue = std::round(wanted[2] * 10) / 10;
      const double lightness = std::round(wanted[0] * 1000) / 1000;
      const double limit = color_field::limit(on, lightness, hue);
      const double part = std::min(1.0, std::round(wanted[1] / limit * 1000) / 1000);
      const double strength = field->pull(on, lightness, hue, part);
      CHECK(std::abs(field->part_of_limit(on, {hue, lightness, strength}) - part) < 1e-9);
      const theme::hex found =
          color_field::nearest(field->color_at(on, {hue, lightness, strength}));
      const auto lab_of = [](theme::hex value) {
        const auto seen = color::convert<color::oklab>(theme::tone_of(value));
        return lab{seen[0], seen[1], seen[2]};
      };
      CHECK(apart(lab_of(found), lab_of(theme::hex(code))) < 0.006);
    }
}

TEST_CASE("field: the knob lies on a color like its own wherever the field has it") {
  const auto field = std::make_unique<color_field>();
  for (const screen on : {screen::srgb, screen::p3}) {
    const std::vector<lab> pixels = drawn(*field, on, 0.7);
    double most = 0;
    for (int y = 1; y < high; y += 7)
      for (int x = 1; x < wide; x += 7) {
        const auto at = field->color_at(on, {color_field::hue_at((x + 0.5) / wide),
                                             color_field::lightness_at((y + 0.5) / high), 0.7});
        const auto knob = color::convert<color::oklab>(at);
        most = std::max(most, apart(pixels[y * wide + x], {knob[0], knob[1], knob[2]}));
      }
    CHECK(most < 0.01);
  }
}

TEST_CASE("field: the line where sRGB ends has sRGB on one side of it alone") {
  const auto field = std::make_unique<color_field>();
  int in = 0, out = 0;
  for (int y = 0; y < high; y += 3)
    for (int x = 0; x < wide; x += 3) {
      const double hue = color_field::hue_at((x + 0.5) / wide);
      const double lightness = color_field::lightness_at((y + 0.5) / high);
      const double chroma = field->color_at(screen::p3, {hue, lightness, 1})[1];
      const double limit = color_field::limit(screen::srgb, lightness, hue);
      const double inside = field->inside_srgb(1, x, y);
      CHECK(std::abs(inside - (limit - chroma)) < 0.003);
      ++(inside < 0 ? out : in);
      CHECK(field->inside_srgb(0.5, x, y) > 0);
    }
  CHECK(in > 100);
  CHECK(out > 100);
}

TEST_CASE("field: while the strength moves it draws one sample of each step") {
  const auto field = std::make_unique<color_field>();
  std::vector<std::uint8_t> all(wide * high * 4), few(wide / 3 * (high / 3) * 4);
  field->draw(screen::srgb, 0.8, 1, all);
  field->draw(screen::srgb, 0.8, 3, few);
  int others = 0;
  for (int y = 0; y < high / 3; ++y)
    for (int x = 0; x < wide / 3 * 4; ++x)
      others +=
          few[y * (wide / 3) * 4 + x] != all[(y * 3 + 1) * wide * 4 + (x / 4 * 3 + 1) * 4 + x % 4];
  CHECK_EQ(others, 0);
}
