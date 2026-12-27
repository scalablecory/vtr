// The pictures that the page shows (ink/picture.hpp): how what a shape covers in part is mixed, and
// that a picture drawn step by step is the one drawn at once. How much of each pixel a shape covers
// is tested in libraries/media/raster.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <vector>

#include <vtr/testing/testing.hpp>

#include "../ink/picture.hpp"

namespace {
namespace raster = vtr::raster;
using places = std::vector<raster::place>;
constexpr std::size_t most = 1 << 14; // edges
constexpr int wide = 60, high = 40;

// A hill as the picture has them, from beyond the left edge to beyond the right one.
places hill(double top, double middle, double low = 30) {
  places out;
  for (int i = 0; i <= 28; ++i) {
    const double x = -6 + 2.6 * i, far = (x - middle) / 12;
    out.push_back({static_cast<float>(x), static_cast<float>(low - top * std::exp(-far * far))});
  }
  return out;
}
const ink::light_codes codes = [] {
  ink::light_codes out;
  out.make();
  return out;
}();
} // namespace

TEST_CASE("ink: the table of codes has for all 65536 values of light the nearest number") {
  int other = 0;
  for (unsigned light = 0; light < 65536; ++light)
    other += codes(light) != vtr::canvas::srgb_code(light);
  CHECK_EQ(other, 0);
}

TEST_CASE("ink: a pixel covered in part is mixed as light is, the inside as a browser does it") {
  // Half of white's light is the code 188, not 128.
  CHECK_EQ(ink::mix_light(codes, 0xffffff, 0x000000, 0.5f), 0xbcbcbcu);
  CHECK_EQ(ink::mix_light(codes, 0x000000, 0xffffff, 0.5f), 0xbcbcbcu);
  CHECK_EQ(ink::mix_light(codes, 0x102030, 0xffeedd, 0), 0x102030u);
  CHECK_EQ(ink::mix_light(codes, 0x102030, 0xffeedd, 1), 0xffeeddu);
  CHECK_EQ(ink::mix_numbers(0xffffff, 0x000000, 0.5f), 0x808080u);
  // A black of 16 % on white: 214 inside; at an edge the light between that and white.
  CHECK_EQ(ink::painted(codes, 0xffffff, {0, 0.16f}, 1), 0xd6d6d6u);
  CHECK_EQ(ink::painted(codes, 0xffffff, {0, 0.16f}, 0.5f),
           ink::mix_light(codes, 0xffffff, 0xd6d6d6, 0.5f));
}

namespace {
struct drawing {
  std::vector<std::uint32_t> memory;
  ink::picture of;
  ink::paint area{0xc63b00, 0.16f}, line{0xc63b00, 1};

  explicit drawing(std::size_t edges = most)
      : memory(ink::picture::bytes_for(wide, high, edges) / 4 + 1) {
    of.size(wide, high, std::as_writable_bytes(std::span(memory)));
    of.clip({4, 2, wide - 3, high - 2});
    of.ground(0xfaf4f3);
    of.line(false, 19.5f, 20.5f, 0xe0dbda);
    of.line(true, 30, 31, 0xe0dbda);
    of.prepare(area);
  }
  void lay(const places& through, float width, ink::paint with) {
    of.over().clear(); // of what was drawn last
    of.over().stroke(through, width);
    of.lay(of.over(), with);
    of.over().clear();
  }
  void draw(const places& one, const places& other, int begin = 0, int end = wide) {
    of.under().clear();
    of.under().between(one, other);
    of.over().clear();
    of.over().stroke(one, 5);
    of.draw(line, begin, end);
  }
  std::vector<std::uint32_t> pixels() const { return {of.pixels().begin(), of.pixels().end()}; }
  // As a color is written, 0xRRGGBB, and 0xff above it when the pixel is opaque.
  std::uint32_t at(int x, int y) const {
    const std::uint32_t is = of.pixels()[static_cast<std::size_t>(y * wide + x)];
    return (is & 0xff000000) | (is & 0xff) << 16 | (is & 0xff00) | (is >> 16 & 0xff);
  }
};
const places level_10{{0, 10}, {60, 10}}, level_30{{0, 30}, {60, 30}};
} // namespace

TEST_CASE("ink: the pixels of shapes are opaque with the ground and its lines worked in, the "
          "others clear") {
  drawing it;
  it.lay(places{{0, 25}, {60, 25}}, 2, {0x221410, 1});
  it.draw(level_10, level_30);
  const auto tint = [](std::uint32_t on) {
    return 0xff000000 | ink::mix_numbers(on, 0xc63b00, 0.16f);
  };
  CHECK_EQ(it.at(10, 5), 0u);              // above the line
  CHECK_EQ(it.at(2, 15), 0u);              // beyond the window
  CHECK_EQ(it.at(10, 10), 0xffc63b00u);    // the line
  CHECK_EQ(it.at(10, 15), tint(0xfaf4f3)); // the area
  CHECK_EQ(it.at(30, 15), tint(0xe0dbda)); // a line of the ground under it
  CHECK_EQ(it.at(10, 20), tint(ink::mix_numbers(0xfaf4f3, 0xe0dbda, 0.5f)));
  CHECK_EQ(it.at(10, 25), 0xff221410u); // the middle lies over the area
  CHECK_EQ(it.at(10, 35), 0u);
  // The line's upper edge is at 7.5: half of a pixel, against the ground.
  CHECK_EQ(it.at(10, 7), 0xff000000 | ink::mix_light(codes, 0xfaf4f3, 0xc63b00, 0.5f));
}

TEST_CASE("ink: a translucent shape in the middle has the area's color under it, and not beyond") {
  drawing it;
  it.lay(places{{20, 0}, {20.01f, 40}}, 6, {0x0000ff, 0.5f});
  it.draw(level_10, level_30);
  CHECK_EQ(it.at(20, 35), 0xff000000 | ink::mix_numbers(0xfaf4f3, 0x0000ff, 0.5f));
  CHECK_EQ(it.at(20, 16), 0xff000000 | ink::mix_numbers(ink::mix_numbers(0xfaf4f3, 0xc63b00, 0.16f),
                                                        0x0000ff, 0.5f));
}

TEST_CASE("ink: a picture that moves, drawn where it changed, is the one drawn at once") {
  std::mt19937 random(26);
  const auto any = [&](double from, double to) {
    return from + (to - from) * static_cast<double>(random() >> 8) / (1 << 24);
  };
  drawing moving;
  places laid, other; // the boost's line in the middle, and the area's other side
  const auto settle = [&](drawing& on, double top) {
    on.lay(hill(top, 25), 1, {0xc63b00, 0.6f});
    on.of.settle();
  };
  settle(moving, 9);
  int partly = 0;
  places now = hill(20, 24);
  for (int step = 0; step < 300; ++step) {
    int begin = 0, end = wide;
    if (step % 50 == 0) { // another setting: the middle but what is settled, and all of the line
      moving.of.clear_middle();
      laid = other = hill(any(5, 24), 30);
      moving.lay(laid, 2, {0x221410, 1});
      now = hill(any(-6, 26), any(10, 50));
    } else { // some places of the line go elsewhere, and of the area's other side
      const auto first = static_cast<std::size_t>(any(0, 25)), last = first + 3;
      for (std::size_t i = first; i <= last; ++i) {
        now[i].down += static_cast<float>(any(-6, 6));
        other[i].down += static_cast<float>(any(-6, 6));
      }
      begin = static_cast<int>(std::floor(now[first < 2 ? 0 : first - 2].across - 7));
      end = static_cast<int>(std::ceil(now[std::min<std::size_t>(last + 2, 28)].across + 7));
      partly += begin > 0 || end < wide;
    }
    const auto before = moving.pixels();
    moving.draw(now, other, begin, end);
    drawing fresh;
    settle(fresh, 9);
    fresh.lay(laid, 2, {0x221410, 1});
    fresh.draw(now, other);
    REQUIRE(moving.pixels() == fresh.pixels());
    // All that is another one now is where the picture says so.
    const auto& told = moving.of.changed();
    const auto after = moving.pixels();
    bool inside = true;
    for (int y = 0; y < high; ++y)
      for (int x = 0; x < wide; ++x)
        if (const auto i = static_cast<std::size_t>(y * wide + x); before[i] != after[i])
          inside &= x >= told.left && x < told.right && y >= told.top && y < told.bottom;
    REQUIRE(inside);
  }
  CHECK(partly > 250);
}

TEST_CASE("ink: what is taken out of the middle goes away, also where nothing moved") {
  drawing it;
  it.lay(level_30, 4, {0x221410, 1});
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0xff221410u);
  it.of.clear_middle();
  it.draw(level_10, level_10, 0, 0);
  CHECK_EQ(it.at(10, 30), 0u);
}

TEST_CASE("ink: another ground takes all shapes away, and a new size begins anew") {
  drawing it;
  it.lay(level_30, 4, {0x221410, 1});
  it.of.settle();
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0xff221410u);
  it.of.ground(0x140c0a);
  it.of.prepare(it.area);
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0u);
  CHECK_EQ(it.at(10, 7), 0xff000000 | ink::mix_light(codes, 0x140c0a, 0xc63b00, 0.5f));
  it.of.clear_middle();
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0u);
}

TEST_CASE("ink: runs of rows have all that was added, and more only when they would be too many") {
  std::mt19937 random(27);
  int joined = 0;
  for (int round = 0; round < 2000; ++round) {
    ink::runs<3> of;
    std::vector<bool> added(60);
    bool exact = true;
    for (int i = 0; i < 5; ++i) {
      const int first = static_cast<int>(random() % 50),
                end = first + static_cast<int>(random() % 9);
      of.add({first, end});
      std::fill(added.begin() + first, added.begin() + end, true);
      std::vector<bool> has(60);
      int before = -1, gaps = 0;
      for (const ink::rows& run : of) {
        REQUIRE(run.first > before); // in order, and apart
        REQUIRE(run.end > run.first);
        std::fill(has.begin() + run.first, has.begin() + run.end, true);
        before = run.end;
      }
      REQUIRE(of.end() - of.begin() <= 3);
      // What is between the runs of what was added, and which of those gaps is filled.
      for (int y = 0; y < 60;) {
        const int from = y;
        while (y < 60 && !added[static_cast<std::size_t>(y)])
          ++y;
        gaps += from > 0 && y < 60 && y > from;
        while (y < 60 && added[static_cast<std::size_t>(y)])
          ++y;
      }
      int more = 0;
      for (std::size_t y = 0; y < 60; ++y) {
        REQUIRE(has[y] >= added[y]);
        more += has[y] != added[y];
      }
      if (exact && gaps <= 2)
        REQUIRE(more == 0);
      else if (exact && gaps == 3) { // four runs, for the first time: the new one joins the nearer
        ++joined;
        int beside = 60;
        for (int y = first - 1; y >= 0 && beside == 60; --y)
          if (added[static_cast<std::size_t>(y)])
            beside = first - 1 - y;
        for (int y = end; y < 60 && y - end < beside; ++y)
          if (added[static_cast<std::size_t>(y)])
            beside = y - end;
        REQUIRE(more == beside);
      }
      exact = exact && more == 0;
    }
  }
  CHECK(joined > 200);
}

TEST_CASE("ink: each shape has room for as many edges as told, and says when it needs more") {
  // Two level lines have one edge each.
  drawing enough(2), short_of_one(1);
  for (drawing* it : {&enough, &short_of_one}) {
    it->of.under().between(level_10, level_30);
    it->of.over().between(level_10, level_30);
  }
  CHECK(enough.of.under().fits());
  CHECK(enough.of.over().fits());
  CHECK(!short_of_one.of.under().fits());
  CHECK(!short_of_one.of.over().fits());
}
