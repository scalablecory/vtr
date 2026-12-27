// What a shape covers of each pixel, against two plain counts: of what lies within its edges
// (edge_area.hpp), and by its definition, every point nearer to the curve than half the width, on a
// fine grid (raster_shares.hpp).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <random>
#include <utility>
#include <vector>

#include <vtr/testing/testing.hpp>

#include "../fuzz/edge_area.hpp"
#include "raster_shares.hpp"

namespace {
namespace raster = vtr::raster;
using shares::drawn, shares::farthest, shares::places, shares::sum;
constexpr int wide = 60, high = 40;

std::vector<float> near_to(const places& through, double width) {
  return shares::near_to(through, width, wide, high);
}
// What the shape that `draw` makes covers, of a picture of 60 x 40.
template <class Draw>
std::vector<float> covered(Draw draw, int begin = 0) {
  drawn it(wide, high, draw);
  REQUIRE(it.of.fits());
  return shares::of(it.of, begin);
}
std::vector<float> stroked(const places& through, float width,
                           raster::ends end = raster::ends::flat, raster::dashes pattern = {}) {
  return covered([&](raster::shape& of) { of.stroke(through, width, end, pattern); });
}

// A hill as a chart has them, from beyond the left edge to beyond the right one.
places hill(double top, double middle, double low = 30) {
  places out;
  for (int i = 0; i <= 28; ++i) {
    const double x = -6 + 2.6 * i, far = (x - middle) / 12;
    out.push_back({static_cast<float>(x), static_cast<float>(low - top * std::exp(-far * far))});
  }
  return out;
}
// The same curve by eight times as many places.
places finer(const places& through) {
  places out;
  const raster::smooth curve(through);
  for (std::size_t i = 0; i + 1 < through.size(); ++i)
    for (int k = 0; k < 8; ++k)
      out.push_back(curve.at(i, static_cast<float>(k) / 8).at);
  out.push_back(through.back());
  return out;
}
} // namespace

TEST_CASE("raster: a chart's shapes are the area within their curves, to 1/90 of a pixel") {
  for (const double middle : {15.3, 27.3, 41.8}) {
    const places one = hill(20, middle), other = hill(9, middle - 6, 34);
    const auto off = [](auto draw) {
      drawn is(wide, high, [&](raster::shape& of) { draw(of, [](const places& a) { return a; }); });
      const drawn fine(wide, high, [&](raster::shape& of) { draw(of, finer); });
      return farthest(shares::of(is.of), raster::sweep_parts::plain(fine.of, 512));
    };
    const auto near = [&](auto draw) { CHECK(off(draw) < 1 / 90.0); };
    near([&](raster::shape& of, auto by) { of.stroke(by(one), 6, raster::ends::round); });
    near([&](raster::shape& of, auto by) { of.stroke(by(one), 1); });
    near([&](raster::shape& of, auto by) {
      of.stroke(by(one), 3, raster::ends::flat, {7.3f, 5.1f});
    });
    near([&](raster::shape& of, auto by) { of.between(by(one), by(other)); });
    near([&](raster::shape& of, auto by) { // two that cross
      of.stroke(by(one), 2);
      of.stroke(by(other), 2);
    });
    near([&](raster::shape& of, auto by) {
      of.clip({5.3f, 11.4f, 50.6f, 28.2f});
      of.stroke(by(one), 4);
    });
  }
}

TEST_CASE("raster: any shape is the area within its edges, to 1/25 of a pixel, most to 1/200") {
  std::mt19937 random(3);
  const auto places_of = [&random](std::size_t count) {
    places out;
    for (std::size_t i = 0; i < count; ++i) {
      const float across = static_cast<float>(random() % 512) / 8 - 2;
      out.push_back({across, static_cast<float>(random() % 352) / 8 - 2});
    }
    return out;
  };
  std::vector<double> off;
  for (int i = 0; i < 300; ++i) {
    const places one = places_of(1 + random() % 6), other = places_of(1 + random() % 6);
    const float width = 0.5f + static_cast<float>(random() % 256) / 32;
    drawn it(wide, high, [&](raster::shape& of) {
      if (i % 2 == 0)
        of.stroke(one, width, raster::ends::round);
      else
        of.between(one, other);
    });
    off.push_back(farthest(shares::of(it.of), raster::sweep_parts::plain(it.of, 256)));
  }
  std::ranges::sort(off);
  CHECK(off.back() < 1 / 25.0);
  CHECK(off[off.size() * 9 / 10] < 1 / 200.0);
}

TEST_CASE("raster: steep lines that cross are the area within their edges, in large pictures too") {
  // The farther to the right, the fewer places a float has between two columns: where two edges
  // cross can be told as the end of the slice that they cross in.
  const auto crossed = [](int width, int height, float across, float by) {
    const auto low = static_cast<float>(height);
    return drawn(width, height, [&](raster::shape& of) {
      of.stroke(places{{across - by, 0}, {across + by, low}}, 3);
      of.stroke(places{{across + by, 0}, {across - by, low}}, 3);
    });
  };
  std::mt19937 random(5);
  for (const int width : {640, 1920, 3840})
    for (int i = 0; i < 15; ++i) {
      const auto across = static_cast<float>(10 + random() % static_cast<unsigned>(width - 20));
      drawn it = crossed(width, width * 9 / 16, across, static_cast<float>(1 + random() % 6));
      CHECK(farthest(shares::of(it.of), raster::sweep_parts::plain(it.of, 256)) < 1 / 50.0);
    }
  drawn one = crossed(640, 360, 320, 1);
  CHECK(std::fabs(double{shares::of(one.of)[148 * 640 + 318]} - 0.675) < 0.005);
}

TEST_CASE("raster: a column with any number of edges that end in it is off by less than 1/14") {
  std::mt19937 random(9);
  const auto part = [&random] { return static_cast<float>(random() % 4096) / 4096; };
  const auto off = [](const raster::shape& of, const std::vector<float>& is) {
    return farthest(is, raster::sweep_parts::plain(of, 128));
  };
  // The wave of a sound, with so many places for each pixel.
  for (const auto& [each, tall] : {std::pair{4, 1000}, {20, 200}, {100, 200}, {300, 1000}}) {
    places wave;
    for (int i = 0; i <= 2 * each; ++i)
      wave.push_back({static_cast<float>(i) / static_cast<float>(each),
                      static_cast<float>(tall) * (0.05f + 0.9f * part())});
    drawn it(2, tall, [&](raster::shape& of) { of.stroke(wave, 1); });
    CHECK(off(it.of, shares::of(it.of)) < 1 / 14.0);
  }
  // Areas below each other that begin and end within one column, two edges each.
  for (const int areas : {32, 33, 257, 1025})
    for (int round = 0; round < 4; ++round) {
      const float step = 1000 / static_cast<float>(areas);
      const auto seed = random;
      drawn it(1, 1000, [&](raster::shape& of) {
        random = seed; // the same areas when it counts and when it draws
        for (int i = 0; i < areas; ++i) {
          const float from = 0.05f + part() * 0.35f, to = 0.5f + part() * 0.45f;
          const float top = static_cast<float>(i) * step, bottom = top + step * 0.7f;
          of.between(places{{from, top}, {to, top}}, places{{from, bottom}, {to, bottom}});
        }
      });
      CHECK(off(it.of, shares::of(it.of)) < 1 / 14.0);
    }
}

TEST_CASE("raster: what lies below and beside each other in a column is the area, to 1/200") {
  const auto off = [](auto draw) {
    drawn it(wide, high, draw);
    return farthest(shares::of(it.of), raster::sweep_parts::plain(it.of, 1024));
  };
  const auto area = [](raster::shape& of, float from, float to, float top, float bottom) {
    of.between(places{{from, top}, {to, top}}, places{{from, bottom}, {to, bottom}});
  };
  // Lines one below the other, near enough that two share a pixel.
  CHECK(off([](raster::shape& of) {
          for (int i = 0; i < 10; ++i)
            of.stroke(places{{0, 2 + 2.6f * static_cast<float>(i)},
                             {30, 4 + 3.1f * static_cast<float>(i)},
                             {60, 1 + 2.7f * static_cast<float>(i)}},
                      1);
        }) < 1 / 200.0);
  // As many edges in one column as are taken apart, each area with other ends.
  CHECK(off([&](raster::shape& of) {
          for (int i = 0; i < 32; ++i) {
            const auto down = 1.1f * static_cast<float>(i), aside = static_cast<float>(i) / 80;
            area(of, 20.05f + aside, 20.95f - aside / 2, down + 1, down + 1.7f);
          }
        }) < 1 / 200.0);
  // Beside each other in a column, both ways around; the second turns the other way.
  for (const auto& [top, bottom] : {std::pair{5.5f, 30.3f}, {30.3f, 5.5f}})
    CHECK(off([&, down = top, up = bottom](raster::shape& of) {
            area(of, 20.1f, 20.4f, down, up);
            area(of, 20.6f, 20.9f, up, down);
          }) < 1 / 200.0);
  // Four that turn both ways, of which the last edges are a fiftieth of a pixel wide.
  CHECK(off([&](raster::shape& of) {
          area(of, 21.86f, 21.15f, 1.375f, 2.25f);
          area(of, 21.13f, 20.98f, 3.125f, 8.75f);
          area(of, 21.93f, 21.16f, 0.125f, 4.375f);
          area(of, 20.96f, 20.98f, 1.25f, 5.875f);
        }) < 1 / 200.0);
  // Two of other widths, whose widths times places are the same: 5 * 5 - 4 * 4 is 3 * 3.
  CHECK(off([&](raster::shape& of) {
          area(of, 20.5f, 20.625f, 1, 20);
          area(of, 20, 20.375f, 22, 3);
        }) < 1 / 200.0);
  // Three beside each other, the middle one twice as wide and turned the other way: no sum over
  // the widths and places of their upper sides tells that these are open.
  const auto three = covered([&](raster::shape& of) {
    area(of, 3, 3.25f, 1, 7);
    area(of, 3.25f, 3.75f, 7, 1);
    area(of, 3.75f, 4, 1, 7);
  });
  for (std::size_t y = 0; y < 10; ++y)
    CHECK_EQ(three[y * wide + 3], y >= 1 && y < 7 ? 1.0f : 0.0f);
}

TEST_CASE("raster: a line below a bundle of forty edges that cross is there in every column") {
  drawn it(wide, high, [](raster::shape& of) {
    for (int i = 0; i < 20; ++i) {
      const float from = 2 + 0.6f * static_cast<float>(i), to = 14 - 0.6f * static_cast<float>(i);
      of.between(places{{10, from}, {30, to}}, places{{10, from + 0.5f}, {30, to + 0.5f}});
    }
    of.between(places{{10, 20.3f}, {30, 25.6f}}, places{{10, 22.1f}, {30, 27.7f}});
  });
  CHECK(farthest(shares::of(it.of), raster::sweep_parts::plain(it.of, 1024)) < 1 / 14.0);
}

TEST_CASE("raster: areas that begin and end anywhere in a column and turn either way are exact") {
  std::mt19937 random(5);
  for (const unsigned grid : {4u, 8u, 4096u})
    for (int round = 0; round < 3000; ++round) {
      const auto at = [&](unsigned most, unsigned parts) {
        return static_cast<float>(random() % most) / static_cast<float>(parts);
      };
      std::vector<std::array<float, 4>> areas(1 + random() % 8);
      for (auto& [from, to, top, bottom] : areas) {
        from = at(2 * grid + 1, grid);
        to = at(2 * grid + 1, grid);
        top = at(80, 8);
        bottom = at(80, 8);
      }
      drawn it(2, 10, [&](raster::shape& of) {
        for (const auto& [from, to, top, bottom] : areas)
          of.between(places{{from, top}, {to, top}}, places{{from, bottom}, {to, bottom}});
      });
      CHECK(farthest(shares::of(it.of), raster::sweep_parts::plain(it.of, 128)) < 1 / 50.0);
    }
}

TEST_CASE("raster: a stroke covers of each pixel what is nearer to its curve than half its width") {
  // The grid itself is off by about 1/80 where an edge is nearly level.
  for (const double width : {1.0, 2.5, 7.5})
    CHECK(farthest(stroked(hill(20, 27.3), static_cast<float>(width)),
                   near_to(hill(20, 27.3), width)) < 0.02);
}

TEST_CASE("raster: a steep stroke, and one with round ends, are what the definition says") {
  const places steep{{20.3f, 5}, {21, 15}, {21.4f, 25}, {24, 34}};
  CHECK(farthest(stroked(steep, 6, raster::ends::round), near_to(steep, 6)) < 0.05);
  // One for which each column still has four slices, a row and a half below each other.
  const places slope{{25, 8}, {29, 32}};
  CHECK(farthest(stroked(slope, 9, raster::ends::round), near_to(slope, 9)) < 0.03);
}

TEST_CASE("raster: a shape that begins within a column covers a part of it") {
  const auto out = stroked({{20.5f, 20}, {40, 20}}, 10);
  CHECK_EQ(out[20 * wide + 20], 0.5f);
  CHECK_EQ(out[20 * wide + 21], 1.0f);
}

TEST_CASE("raster: a level line is as wide as told, wherever it lies in the pixels") {
  for (const float down : {10.0f, 10.25f, 10.5f, 10.9f}) {
    const auto out = stroked({{0, down}, {60, down}}, 2.5f);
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

TEST_CASE("raster: what a shape covers twice counts once") {
  const auto twice = covered([](raster::shape& of) {
    of.stroke(hill(20, 27.3), 5);
    of.stroke(hill(20, 27.3), 5);
  });
  CHECK(farthest(stroked(hill(20, 27.3), 5), twice) < 1e-4);
  // Two that cross: nowhere more than all of a pixel, and the middle of the crossing whole.
  const auto out = covered([](raster::shape& of) {
    of.stroke(places{{10, 10}, {50, 30}}, 6);
    of.stroke(places{{10, 30}, {50, 10}}, 6);
  });
  CHECK_EQ(*std::ranges::max_element(out), 1.0f);
  CHECK_EQ(out[20 * wide + 30], 1.0f);
}

TEST_CASE("raster: dashes are as long as told, along the curve") {
  const auto out = stroked({{5, 20}, {55, 20}}, 4, raster::ends::flat, {7, 5});
  // 50 long: on from 0, 12, 24, 36 and 48, the last for 2.
  CHECK(std::fabs(sum(out) - 4 * (4 * 7 + 2)) < 0.5);
  for (const auto& [x, on] : {std::pair{8, 1.0f}, {14, 0.0f}, {20, 1.0f}, {26, 0.0f}, {54, 1.0f}})
    CHECK_EQ(out[static_cast<std::size_t>(20 * wide + x)], on);
  // On a slope they are as long as on a level line.
  const auto slope = stroked({{5, 5}, {45, 35}}, 4, raster::ends::flat, {7, 5});
  CHECK(std::fabs(sum(slope) - 4 * (4 * 7 + 2)) < 1);
}

TEST_CASE("raster: a round end adds half a disk, a flat one nothing") {
  const places line{{20, 20}, {40, 22}};
  const double body = 8 * std::hypot(20.0, 2.0);
  CHECK(std::fabs(sum(stroked(line, 8)) - body) < 0.5);
  CHECK(std::fabs(sum(stroked(line, 8, raster::ends::round)) - body - 16 * 3.14159265) < 1);
}

TEST_CASE("raster: the area between two curves, on either side, and whole rows told as whole") {
  const places a = hill(20, 20), b = hill(16, 34);
  drawn area(wide, high, [&](raster::shape& of) { of.between(a, b); });
  const auto out = shares::of(area.of);
  const raster::smooth one(a), other(b);
  double all = 0;
  for (int x = 0; x < wide * 10; ++x) {
    const double at = (x / 10.0 + 0.05 + 6) / 2.6;
    const auto i = static_cast<std::size_t>(at);
    const auto part = static_cast<float>(at - static_cast<double>(i));
    all += std::fabs(double{one.at(i, part).at.down} - double{other.at(i, part).at.down}) / 10;
  }
  CHECK(std::fabs(sum(out) - all) < 0.02 * all);

  int whole = 0;
  for (raster::sweep column(area.of); column.next();)
    whole += std::max(0, column.rows().whole_end - column.rows().whole);
  CHECK(whole > 0.6 * all);
}

TEST_CASE("raster: nothing is covered beyond the window, whose edges can lie within a pixel") {
  const auto out = covered([](raster::shape& of) {
    of.clip({10.5f, 12.25f, 40, 30});
    of.stroke(places{{0, 20}, {60, 20}}, 30);
  });
  CHECK(std::fabs(sum(out) - (40 - 10.5) * (30 - 12.25)) < 0.01);
  CHECK_EQ(out[20 * wide + 9], 0.0f);
  CHECK_EQ(out[20 * wide + 10], 0.5f);
  CHECK_EQ(out[12 * wide + 20], 0.75f);
  CHECK_EQ(out[20 * wide + 40], 0.0f);
}

TEST_CASE("raster: a sweep that begins at a later column gives the same from there on") {
  const auto draw = [](raster::shape& of) { of.stroke(hill(24, 27.3), 5); };
  const auto all = covered(draw), part = covered(draw, 23);
  for (std::size_t y = 0; y < high; ++y)
    for (std::size_t x = 0; x < wide; ++x)
      CHECK_EQ(part[y * wide + x], x < 23 ? 0 : all[y * wide + x]);
}

TEST_CASE("raster: the smooth curve goes through its places, and near what they were taken from") {
  const places through = hill(20, 27.3);
  const raster::smooth curve(through);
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
