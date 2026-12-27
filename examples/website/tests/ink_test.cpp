// The curves of Contour's pictures (ink/): what a stroke covers of each pixel against its
// definition, every point nearer to the curve than half the width, counted on a fine grid; how
// what is covered in part is mixed; and that a picture drawn step by step is the one drawn at once.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <vector>

#include <vtr/testing/testing.hpp>

#include "../ink/picture.hpp"

namespace {
using places = std::vector<ink::place>;
constexpr std::size_t most = 1 << 14;
constexpr int wide = 60, high = 40;

// What a shape covers, for each pixel of 60 x 40, row by row.
std::vector<float> covered(ink::shape<most>& of, ink::window inside = {0, 0, wide, high},
                           int begin = 0) {
  std::vector<std::int32_t> heads(wide);
  std::vector<float> rows(high + 2), out(static_cast<std::size_t>(wide * high));
  ink::coverage<most> sweep(of, inside, heads, rows, begin);
  for (int x = begin; x < wide; ++x) {
    const auto at = sweep.column(x);
    for (int y = at.first; y < at.end; ++y)
      out[static_cast<std::size_t>(y * wide + x)] =
          y >= at.whole && y < at.whole_end ? 1 : rows[static_cast<std::size_t>(y)];
    sweep.wipe();
  }
  CHECK(std::ranges::all_of(rows, [](float each) { return each == 0; }));
  return out;
}
double sum(const std::vector<float>& of) {
  double all = 0;
  for (const float each : of)
    all += double{each};
  return all;
}
double farthest(const std::vector<float>& a, const std::vector<float>& b) {
  double out = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    out = std::max(out, std::fabs(double{a[i]} - double{b[i]}));
  return out;
}

// The same by the definition: the share of a grid of 40 x 40 places in each pixel that are nearer
// to the curve than half the width.
std::vector<float> near_to(const places& through, double width) {
  const ink::smooth curve(through);
  std::vector<ink::place> fine;
  for (std::size_t i = 0; i + 1 < through.size(); ++i)
    for (int k = 0; k <= 50; ++k)
      fine.push_back(curve.at(i, static_cast<float>(k) / 50).at);
  constexpr int grid = 40;
  std::vector<float> out(static_cast<std::size_t>(wide * high));
  for (int y = 0; y < high; ++y)
    for (int x = 0; x < wide; ++x) {
      std::vector<std::size_t> beside; // the pieces that can reach this pixel
      for (std::size_t i = 0; i + 1 < fine.size(); ++i)
        if (std::hypot(double{fine[i].across} - x - 0.5, double{fine[i].down} - y - 0.5) <
            width / 2 + 2)
          beside.push_back(i);
      int count = 0;
      for (int j = 0; j < grid * grid && !beside.empty(); ++j) {
        const double px = x + (j % grid + 0.5) / grid, py = y + (j / grid + 0.5) / grid;
        count += std::ranges::any_of(beside, [&](std::size_t i) {
          const double ax = double{fine[i].across}, ay = double{fine[i].down};
          const double dx = double{fine[i + 1].across} - ax, dy = double{fine[i + 1].down} - ay;
          const double long2 = dx * dx + dy * dy;
          const double part =
              long2 == 0 ? 0 : std::clamp(((px - ax) * dx + (py - ay) * dy) / long2, 0.0, 1.0);
          return std::hypot(px - ax - part * dx, py - ay - part * dy) < width / 2;
        });
      }
      out[static_cast<std::size_t>(y * wide + x)] = static_cast<float>(count) / (grid * grid);
    }
  return out;
}

// A hill as the picture has them, from beyond the left edge to beyond the right one.
places hill(double top, double middle, double low = 30) {
  places out;
  for (int i = 0; i <= 28; ++i) {
    const double x = -6 + 2.6 * i, far = (x - middle) / 12;
    out.push_back({static_cast<float>(x), static_cast<float>(low - top * std::exp(-far * far))});
  }
  return out;
}
} // namespace

TEST_CASE("ink: a stroke covers of each pixel what is nearer to its curve than half its width") {
  for (const double width : {1.0, 2.5, 7.5}) {
    ink::shape<most> line;
    line.stroke(hill(20, 27.3), static_cast<float>(width));
    // The grid itself is off by about 1/80 where an edge is nearly level.
    CHECK(farthest(covered(line), near_to(hill(20, 27.3), width)) < 0.02);
  }
}

TEST_CASE("ink: a steep stroke, and one with round ends, are what the definition says") {
  const places steep{{20.3f, 5}, {21, 15}, {21.4f, 25}, {24, 34}};
  ink::shape<most> line;
  line.stroke(steep, 6, ink::ends::round);
  CHECK(farthest(covered(line), near_to(steep, 6)) < 0.05);
  // One for which each column still has four slices, a row and a half below each other.
  const places slope{{25, 8}, {29, 32}};
  line.clear();
  line.stroke(slope, 9, ink::ends::round);
  CHECK(farthest(covered(line), near_to(slope, 9)) < 0.03);
}

TEST_CASE("ink: a shape that begins within a column covers a part of it") {
  ink::shape<most> line;
  line.stroke(places{{20.5f, 20}, {40, 20}}, 10);
  const auto out = covered(line);
  CHECK_EQ(out[20 * wide + 20], 0.5f);
  CHECK_EQ(out[20 * wide + 21], 1.0f);
}

TEST_CASE("ink: a level line is as wide as told, wherever it lies in the pixels") {
  for (const float down : {10.0f, 10.25f, 10.5f, 10.9f}) {
    ink::shape<most> line;
    line.stroke(places{{0, down}, {60, down}}, 2.5f);
    const auto out = covered(line);
    double column = 0;
    for (std::size_t y = 0; y < high; ++y) {
      const double from = std::max(static_cast<double>(y), double{down} - 1.25);
      const double to = std::min(static_cast<double>(y) + 1, double{down} + 1.25);
      CHECK(std::fabs(double{out[y * wide + 30]} - std::max(0.0, to - from)) < 1e-5);
      column += double{out[y * wide + 30]};
    }
    CHECK(std::fabs(column - 2.5) < 1e-4);
  }
}

TEST_CASE("ink: what a shape covers twice counts once") {
  ink::shape<most> once, twice;
  once.stroke(hill(20, 27.3), 5);
  for (int i = 0; i < 2; ++i)
    twice.stroke(hill(20, 27.3), 5);
  CHECK(farthest(covered(once), covered(twice)) < 1e-4);
  // Two that cross: nowhere more than all of a pixel, and the middle of the crossing whole.
  ink::shape<most> cross;
  cross.stroke(places{{10, 10}, {50, 30}}, 6);
  cross.stroke(places{{10, 30}, {50, 10}}, 6);
  const auto out = covered(cross);
  CHECK_EQ(*std::ranges::max_element(out), 1.0f);
  CHECK_EQ(out[20 * wide + 30], 1.0f);
}

TEST_CASE("ink: dashes are as long as told, along the curve") {
  ink::shape<most> dashed;
  dashed.stroke(places{{5, 20}, {55, 20}}, 4, ink::ends::flat, {7, 5});
  const auto out = covered(dashed);
  // 50 long: on from 0, 12, 24, 36 and 48, the last for 2.
  CHECK(std::fabs(sum(out) - 4 * (4 * 7 + 2)) < 0.5);
  for (const auto& [x, on] : {std::pair{8, 1.0f}, {14, 0.0f}, {20, 1.0f}, {26, 0.0f}, {54, 1.0f}})
    CHECK_EQ(out[static_cast<std::size_t>(20 * wide + x)], on);
  // On a slope they are as long as on a level line.
  ink::shape<most> slope;
  slope.stroke(places{{5, 5}, {45, 35}}, 4, ink::ends::flat, {7, 5});
  CHECK(std::fabs(sum(covered(slope)) - 4 * (4 * 7 + 2)) < 1);
}

TEST_CASE("ink: a round end adds half a disk, a flat one nothing") {
  ink::shape<most> flat, round;
  flat.stroke(places{{20, 20}, {40, 22}}, 8);
  round.stroke(places{{20, 20}, {40, 22}}, 8, ink::ends::round);
  const double body = 8 * std::hypot(20.0, 2.0);
  CHECK(std::fabs(sum(covered(flat)) - body) < 0.5);
  CHECK(std::fabs(sum(covered(round)) - body - 16 * 3.14159265) < 1);
}

TEST_CASE("ink: the area between two curves, on either side, and whole rows told as whole") {
  const places a = hill(20, 20), b = hill(16, 34);
  ink::shape<most> area;
  area.between(a, b);
  const auto out = covered(area);
  const ink::smooth one(a), other(b);
  double all = 0;
  for (int x = 0; x < wide * 10; ++x) {
    const double at = (x / 10.0 + 0.05 + 6) / 2.6;
    const auto i = static_cast<std::size_t>(at);
    const auto part = static_cast<float>(at - static_cast<double>(i));
    all += std::fabs(double{one.at(i, part).at.down} - double{other.at(i, part).at.down}) / 10;
  }
  CHECK(std::fabs(sum(out) - all) < 0.02 * all);

  std::vector<std::int32_t> heads(wide);
  std::vector<float> rows(high + 2);
  ink::coverage<most> sweep(area, {0, 0, wide, high}, heads, rows);
  int whole = 0;
  for (int x = 0; x < wide; ++x) {
    const auto at = sweep.column(x);
    whole += std::max(0, at.whole_end - at.whole);
    sweep.wipe();
  }
  CHECK(whole > 0.6 * all);
}

TEST_CASE("ink: nothing is covered beyond the window, whose edges can lie within a pixel") {
  ink::shape<most> line;
  line.stroke(places{{0, 20}, {60, 20}}, 30);
  const auto out = covered(line, {10.5f, 12.25f, 40, 30});
  CHECK(std::fabs(sum(out) - (40 - 10.5) * (30 - 12.25)) < 0.01);
  CHECK_EQ(out[20 * wide + 9], 0.0f);
  CHECK_EQ(out[20 * wide + 10], 0.5f);
  CHECK_EQ(out[12 * wide + 20], 0.75f);
  CHECK_EQ(out[20 * wide + 40], 0.0f);
}

TEST_CASE("ink: a sweep that begins at a later column gives the same from there on") {
  ink::shape<most> line;
  line.stroke(hill(24, 27.3), 5);
  const auto all = covered(line), part = covered(line, {0, 0, wide, high}, 23);
  for (std::size_t y = 0; y < high; ++y)
    for (std::size_t x = 0; x < wide; ++x)
      CHECK_EQ(part[y * wide + x], x < 23 ? 0 : all[y * wide + x]);
}

TEST_CASE("ink: the smooth curve goes through its places, and near what they were taken from") {
  const places through = hill(20, 27.3);
  const ink::smooth curve(through);
  double off = 0, straight = 0;
  for (std::size_t i = 0; i + 1 < through.size(); ++i) {
    CHECK_EQ(curve.at(i, 0).at.down, through[i].down);
    CHECK(std::fabs(curve.at(i, 1).at.across - through[i + 1].across) < 1e-5f);
    const auto half = curve.at(i, 0.5f).at;
    const double far = (double{half.across} - 27.3) / 12, true_one = 30 - 20 * std::exp(-far * far);
    off = std::max(off, std::fabs(double{half.down} - true_one));
    straight =
        std::max(straight,
                 std::fabs((double{through[i].down} + double{through[i + 1].down}) / 2 - true_one));
  }
  CHECK(straight > 0.2);
  CHECK(off < 0.02);
}

TEST_CASE("ink: a shape with more edges than fit says so until it is cleared") {
  ink::shape<8> small;
  small.stroke(places{{0, 0}, {25, 1}}, 1);
  CHECK(small.full());
  small.clear();
  small.between(places{{0, 0}, {2, 1}}, places{{0, 3}, {2, 3}});
  CHECK(!small.full());
}

TEST_CASE("ink: a pixel covered in part is mixed as light is, the inside as a browser does it") {
  // Half of white's light is the code 188, not 128.
  CHECK_EQ(ink::mix_light(0xffffff, 0x000000, 0.5f), 0xbcbcbcu);
  CHECK_EQ(ink::mix_light(0x000000, 0xffffff, 0.5f), 0xbcbcbcu);
  CHECK_EQ(ink::mix_light(0x102030, 0xffeedd, 0), 0x102030u);
  CHECK_EQ(ink::mix_light(0x102030, 0xffeedd, 1), 0xffeeddu);
  CHECK_EQ(ink::mix_numbers(0xffffff, 0x000000, 0.5f), 0x808080u);
  // A black of 16 % on white: 214 inside; at an edge the light between that and white.
  CHECK_EQ(ink::painted(0xffffff, {0, 0.16f}, 1), 0xd6d6d6u);
  CHECK_EQ(ink::painted(0xffffff, {0, 0.16f}, 0.5f), ink::mix_light(0xffffff, 0xd6d6d6, 0.5f));
}

namespace {
struct drawing {
  using picture = ink::picture<most>;
  std::vector<std::uint32_t> memory =
      std::vector<std::uint32_t>(picture::bytes_for(wide, high) / 4);
  std::unique_ptr<picture> of = std::make_unique<picture>();
  ink::paint area{0xc63b00, 0.16f}, line{0xc63b00, 1};

  drawing() {
    of->size(wide, high, std::as_writable_bytes(std::span(memory)));
    of->clip({4, 2, wide - 3, high - 2});
    of->ground(0xfaf4f3);
    of->line(false, 19.5f, 20.5f, 0xe0dbda);
    of->line(true, 30, 31, 0xe0dbda);
    of->prepare(area);
  }
  void lay(const places& through, float width, ink::paint with) {
    of->over().clear(); // of what was drawn last
    of->over().stroke(through, width);
    of->lay(of->over(), with);
    of->over().clear();
  }
  void draw(const places& one, const places& other, int begin = 0, int end = wide) {
    of->under().clear();
    of->under().between(one, other);
    of->over().clear();
    of->over().stroke(one, 5);
    of->draw(line, begin, end);
  }
  std::vector<std::uint32_t> pixels() const { return {of->pixels().begin(), of->pixels().end()}; }
  // As a color is written, 0xRRGGBB, and 0xff above it when the pixel is opaque.
  std::uint32_t at(int x, int y) const {
    const std::uint32_t is = of->pixels()[static_cast<std::size_t>(y * wide + x)];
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
  CHECK_EQ(it.at(10, 7), 0xff000000 | ink::mix_light(0xfaf4f3, 0xc63b00, 0.5f));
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
  const places boost = hill(18, 30);
  const auto settle = [&](drawing& on, double top) {
    on.lay(hill(top, 25), 1, {0xc63b00, 0.6f});
    on.of->settle();
  };
  settle(moving, 9);
  int partly = 0;
  places now = hill(20, 24);
  for (int step = 0; step < 300; ++step) {
    int begin = 0, end = wide;
    if (step % 50 == 0) { // another setting: the middle but what is settled, and all of the line
      moving.of->clear_middle();
      moving.lay(boost, 2, {0x221410, 1});
      now = hill(any(-6, 26), any(10, 50));
    } else { // some places of the line go elsewhere
      const auto first = static_cast<std::size_t>(any(0, 25)), last = first + 3;
      for (std::size_t i = first; i <= last; ++i)
        now[i].down += static_cast<float>(any(-6, 6));
      begin = static_cast<int>(std::floor(now[first < 2 ? 0 : first - 2].across - 7));
      end = static_cast<int>(std::ceil(now[std::min<std::size_t>(last + 2, 28)].across + 7));
      partly += begin > 0 || end < wide;
    }
    const auto before = moving.pixels();
    moving.draw(now, boost, begin, end);
    drawing fresh;
    settle(fresh, 9);
    fresh.lay(boost, 2, {0x221410, 1});
    fresh.draw(now, boost);
    REQUIRE(moving.pixels() == fresh.pixels());
    // All that is another one now is where the picture says so.
    const auto& told = moving.of->changed();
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
  it.of->clear_middle();
  it.draw(level_10, level_10, 0, 0);
  CHECK_EQ(it.at(10, 30), 0u);
}

TEST_CASE("ink: another ground takes all shapes away, and a new size begins anew") {
  drawing it;
  it.lay(level_30, 4, {0x221410, 1});
  it.of->settle();
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0xff221410u);
  it.of->ground(0x140c0a);
  it.of->prepare(it.area);
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0u);
  CHECK_EQ(it.at(10, 7), 0xff000000 | ink::mix_light(0x140c0a, 0xc63b00, 0.5f));
  it.of->clear_middle();
  it.draw(level_10, level_10);
  CHECK_EQ(it.at(10, 30), 0u);
}
