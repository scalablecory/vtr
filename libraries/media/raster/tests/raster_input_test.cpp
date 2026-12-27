// The memory that a shape asks for, and places, widths and dashes that no chart should give it:
// each has a defined answer, and the work for it a bound.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <limits>
#include <random>
#include <span>
#include <vector>

#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include "../fuzz/edge_area.hpp"
#include "../fuzz/plain_area.hpp"
#include "raster_shares.hpp"

namespace {
namespace raster = vtr::raster;
using shares::drawn, shares::farthest, shares::places, shares::sum;
constexpr int wide = 60, high = 40;
constexpr float no_number = std::numeric_limits<float>::quiet_NaN();
constexpr float endless = std::numeric_limits<float>::infinity();
constexpr auto round_ends = raster::ends::round;

void check_near(double is, double should, double by) {
  if (!(std::fabs(is - should) <= by))
    CHECK_EQ(is, should); // which says both
}

template <class Draw>
std::vector<float> covered(Draw draw) {
  drawn it(wide, high, draw);
  REQUIRE(it.of.fits());
  const auto out = shares::of(it.of);
  for (const float each : out)
    REQUIRE((each >= 0 && each <= 1)); // which no NaN is
  return out;
}
std::vector<float> stroked(const places& through, float width, raster::ends end = round_ends,
                           raster::dashes pattern = {}) {
  return covered([&](raster::shape& of) { of.stroke(through, width, end, pattern); });
}
// How many edges a stroke has in this picture.
std::size_t edges_of(const places& through, float width, raster::ends end = round_ends,
                     raster::dashes pattern = {}) {
  raster::shape of(wide, high);
  of.stroke(through, width, end, pattern);
  return (of.bytes() - raster::bytes_for(wide, high, 0)) /
         (raster::bytes_for(0, 0, 1) - raster::bytes_for(0, 0, 0));
}
const places slope{{5, 8}, {30, 20}, {55, 33}};
} // namespace

TEST_CASE("raster: a shape says how many bytes it needs, and covers nothing with one edge less") {
  const auto draw = [](raster::shape& of) { of.stroke(slope, 4, round_ends); };
  raster::shape of(wide, high);
  CHECK(!of.fits()); // not even the picture's columns
  draw(of);
  const std::size_t bytes = of.bytes();
  CHECK_EQ(bytes, raster::bytes_for(wide, high, edges_of(slope, 4)));
  std::vector<std::byte> memory(bytes + 16);
  const auto from = [&](std::size_t start, std::size_t size) {
    std::ranges::fill(memory, std::byte{0x5a});
    of.use(wide, high, std::span(memory).subspan(start, size));
    draw(of);
    CHECK_EQ(of.bytes(), bytes);
    return of.fits();
  };
  const std::size_t edge = raster::bytes_for(0, 0, 1) - raster::bytes_for(0, 0, 0);
  CHECK(from(0, bytes));
  const auto all = shares::of(of);
  CHECK(sum(all) > 100);
  for (std::size_t start = 1; start < 8; ++start) { // wherever the memory begins
    CHECK(from(start, bytes));
    CHECK(shares::of(of) == all);
    CHECK(std::ranges::all_of(std::span(memory).subspan(start + bytes), // nothing beyond it
                              [](std::byte each) { return each == std::byte{0x5a}; }));
  }
  CHECK(!from(0, bytes - edge));
  CHECK_EQ(sum(shares::of(of)), 0.0);
  int calls = 0;
  CHECK(!raster::each_pixel(of, [&](int, int, float) { ++calls; }));
  CHECK_EQ(calls, 0);
  CHECK(!from(0, raster::bytes_for(wide, high, 0) - 1));
  CHECK_EQ(sum(shares::of(of)), 0.0);
}

TEST_CASE("raster: a shape that was too large says so until it is empty, and is then as new") {
  std::vector<std::byte> memory(raster::bytes_for(wide, high, edges_of(slope, 4)));
  raster::shape of(wide, high, memory);
  CHECK(of.fits()); // an empty one
  of.stroke(slope, 4, round_ends);
  const auto once = shares::of(of);
  of.stroke(slope, 4, round_ends);
  CHECK(!of.fits());
  of.clear();
  CHECK(of.fits());
  CHECK_EQ(of.bytes(), raster::bytes_for(wide, high, 0));
  CHECK_EQ(sum(shares::of(of)), 0.0);
  of.stroke(slope, 4, round_ends);
  CHECK(shares::of(of) == once);
  CHECK(shares::of(of) == once); // a sweep leaves the shape as it was
  // Another window, or another picture, begins with an empty one too.
  of.clip({0, 0, wide, high});
  CHECK_EQ(sum(shares::of(of)), 0.0);
  of.stroke(slope, 4, round_ends);
  CHECK(shares::of(of) == once);
  of.use(wide, high, memory);
  CHECK_EQ(sum(shares::of(of)), 0.0);
}

TEST_CASE("raster: hundreds of lines through one slice all count") {
  // Level lines of the same height each cover their rows once, and the gaps between them stay.
  for (const int lines : {16, 17, 48, 49, 200}) {
    const auto draw = [&](raster::shape& of) {
      for (int i = 0; i < lines; ++i) {
        // Not in the order of their heights.
        const auto down = static_cast<float>(i * 11 % lines) * 200 / static_cast<float>(lines);
        of.stroke(places{{0, down + 0.25f}, {20, down + 0.25f}}, 0.5f);
      }
    };
    drawn it(20, 200, draw);
    check_near(sum(shares::of(it.of)), 20 * 0.5 * lines, 0.01 * lines);
  }
  // An area ends in the middle of a column, where many lines begin above the picture: that column
  // is covered by half.
  const auto out = covered([](raster::shape& of) {
    of.between(places{{0, 10}, {10.5f, 10}}, places{{0, 30}, {10.5f, 30}});
    for (int i = 0; i < 20; ++i)
      of.stroke(places{{10.5f, -5.0f - static_cast<float>(i)}, {30, -5.0f - static_cast<float>(i)}},
                0.5f);
  });
  CHECK_EQ(out[20 * wide + 9], 1.0f);
  CHECK_EQ(out[20 * wide + 10], 0.5f);
}

TEST_CASE(
    "raster: where forty lines cross, a pixel has at least the most of one, at most the sum") {
  std::mt19937 random(5);
  std::vector<places> lines;
  for (int i = 0; i < 40; ++i)
    lines.push_back({{0, static_cast<float>(random() % 400) / 10},
                     {30, static_cast<float>(random() % 400) / 10},
                     {60, static_cast<float>(random() % 400) / 10}});
  const auto all = covered([&](raster::shape& of) {
    for (const auto& each : lines)
      of.stroke(each, 0.4f);
  });
  std::vector<double> most(all.size()), together(all.size());
  for (const auto& each : lines) {
    const auto alone = stroked(each, 0.4f, raster::ends::flat);
    for (std::size_t i = 0; i < all.size(); ++i) {
      most[i] = std::max(most[i], double{alone[i]});
      together[i] += double{alone[i]};
    }
  }
  int lit = 0;
  for (std::size_t i = 0; i < all.size(); ++i) {
    REQUIRE(double{all[i]} > most[i] - 0.05);
    REQUIRE(double{all[i]} < together[i] + 0.05);
    lit += all[i] > 0;
  }
  CHECK(lit > 1000);
}

TEST_CASE("raster: where a place is no number, a stroke has a gap") {
  const places one{{5, 10}, {15, 12}, {25, 9}}, other{{35, 20}, {45, 25}};
  const auto parts = covered([&](raster::shape& of) {
    of.stroke(one, 3, round_ends);
    of.stroke(other, 3, round_ends);
  });
  for (const raster::place bad : {raster::place{no_number, 10}, raster::place{30, no_number},
                                  raster::place{endless, 10}, raster::place{30, -endless}}) {
    places all{bad};
    all.insert(all.end(), one.begin(), one.end());
    all.insert(all.end(), 2, bad);
    all.insert(all.end(), other.begin(), other.end());
    all.push_back(bad);
    CHECK(stroked(all, 3) == parts);
    CHECK_EQ(sum(stroked({bad, bad}, 3)), 0.0);
  }
}

TEST_CASE("raster: where a place of either is no number, an area has a gap") {
  const places above{{5, 10}, {15, 12}, {25, 9}, {35, 11}, {45, 10}};
  const places below{{5, 30}, {15, 30}, {25, 30}, {35, 30}, {45, 30}};
  const auto parts = covered([&](raster::shape& of) {
    of.between(std::span(above).first(2), std::span(below).first(2));
    of.between(std::span(above).last(2), std::span(below).last(2));
  });
  CHECK(sum(parts) > 300);
  for (const bool first : {true, false}) {
    places a = above, b = below;
    (first ? a : b)[2].down = no_number;
    CHECK(covered([&](raster::shape& of) { of.between(a, b); }) == parts);
    // Which place belongs to which is not known when they have another number.
    b.push_back({50, 30});
    CHECK_EQ(sum(covered([&](raster::shape& of) { of.between(a, b); })), 0.0);
  }
}

TEST_CASE("raster: an area is closed by straight lines, whatever number of places each has") {
  const places level{{10, 30}, {50, 30}}, roof{{10, 10}, {20, 10}, {30, 10}, {50, 10}};
  check_near(sum(covered([&](raster::shape& of) { of.between(roof, level); })), 800, 0.01);
  // From (10, 10) to (20, 30), and from (50, 10) to (40, 30).
  const places shorter{{20, 30}, {40, 30}};
  check_near(sum(covered([&](raster::shape& of) { of.between(roof, shorter); })), 600, 0.5);
  // One place: a triangle. None: nothing.
  check_near(sum(covered([&](raster::shape& of) { of.between(roof, places{{30, 30}}); })), 400,
             0.5);
  CHECK_EQ(sum(covered([&](raster::shape& of) { of.between(roof, places{}); })), 0.0);
  CHECK_EQ(sum(covered([&](raster::shape& of) { of.between(places{}, roof); })), 0.0);
}

TEST_CASE("raster: the slow count that the fuzzer compares areas with is right for known ones") {
  // From (4, 4) to (12, 10), and one whose sides cross in the middle: two triangles.
  const auto count = [](const places& one, const places& other) {
    return plain::inside(plain::around(one, other), 16, 12, 16);
  };
  const auto box = count({{4, 4}, {12, 4}}, {{4, 10}, {12, 10}});
  check_near(sum(box), 48, 1e-3);
  CHECK_EQ(box[4 * 16 + 4], 1.0f);
  CHECK_EQ(box[4 * 16 + 3], 0.0f);
  CHECK_EQ(box[3 * 16 + 4], 0.0f);
  check_near(sum(count({{4, 2}, {12, 10}}, {{4, 10}, {12, 2}})), 32, 0.5);
  // Half of what goes beyond the picture.
  check_near(sum(count({{-8, 2}, {8, 2}}, {{-8, 6}, {8, 6}})), 32, 1e-3);
}

TEST_CASE("raster: a place far beyond the picture is drawn as far as `reach`, in bounded steps") {
  // Level, so that its height does not depend on how far it goes.
  const auto level = stroked({{-20, 20}, {80, 20}}, 4);
  for (const float far : {1e4f, 1e9f, 3e38f}) {
    const places through{{-far, 20}, {far, 20}};
    CHECK(farthest(stroked(through, 4), level) < 0.001);
    CHECK(edges_of(through, 4) <= 2 * raster::shape::most_steps);
    CHECK(edges_of({{-far, -far}, {far, far}, {-far, 7}, {9, far}}, 4) < 2000);
  }
  // So far to the right that the line is upright here.
  CHECK_EQ(sum(stroked({{3e38f, 5}, {3e38f, 9}}, 4)), 0.0);
}

TEST_CASE("raster: an area whose ends are far beyond the picture is drawn as far as `reach`") {
  // Its two ends are straight lines, from place to place: for each of the four one is far away.
  for (const float far : {3e38f, -3e38f})
    for (std::size_t which = 0; which < 4; ++which) {
      const auto area = [&](float down) {
        places all{{0, 7}, {50, 12}, {4.5f, 25}, {50, 30}};
        all[which].down = down;
        return covered([&](raster::shape& of) {
          of.between(std::span(all).first(2), std::span(all).last(2));
        });
      };
      const auto near = area(far > 0 ? raster::reach : -raster::reach);
      CHECK(sum(near) > 100);
      CHECK(area(far) == near);
    }
}

TEST_CASE("raster: a place that is the same as the one before it changes nothing") {
  const places through{{5, 30}, {20, 8}, {40, 22}, {55, 15}};
  const auto once = stroked(through, 5);
  for (const std::size_t times : {2u, 3u, 9u}) {
    places again;
    for (const auto& each : through)
      again.insert(again.end(), times, each);
    CHECK(stroked(again, 5) == once);
  }
}

TEST_CASE("raster: a single place, or many equal ones, is a disk with round ends, else nothing") {
  for (const std::size_t times : {1u, 2u, 5u}) {
    const places through(times, {30.5f, 20.5f});
    CHECK_EQ(sum(stroked(through, 12, raster::ends::flat)), 0.0);
    const auto dot = stroked(through, 12);
    check_near(sum(dot), 3.14159265 * 36, 1); // of straight pieces, so a little less
    CHECK(farthest(dot, shares::near_to(places{{30.5f, 20.5f}}, 12, wide, high)) < 0.05);
  }
  CHECK_EQ(sum(stroked({}, 12)), 0.0);
}

TEST_CASE("raster: a stroke is there only with a width above 0, and one without end covers all") {
  for (const float width : {0.0f, -3.0f, no_number, -endless}) {
    CHECK_EQ(sum(stroked(slope, width)), 0.0);
    CHECK_EQ(edges_of(slope, width), std::size_t{0});
  }
  for (const float width : {1e4f, 1e9f, endless})
    CHECK_EQ(sum(stroked(slope, width)), double{wide * high});
  // A very thin one still has its area.
  check_near(sum(stroked({{10, 20.5f}, {50, 20.5f}}, 0.05f, raster::ends::flat)), 2, 0.05);
}

TEST_CASE("raster: a line that turns back on itself, or sharply, is filled at the turn") {
  // The tolerance is what is left where the edges on the inside of a turn cross.
  for (const places& through :
       {places{{10, 20}, {50, 20}, {10, 20}}, places{{10, 10}, {50, 20}, {12, 24}},
        places{{30, 5}, {30, 35}, {34, 5}}, places{{10, 8}, {11, 30}, {50, 30}},
        places{{15, 20}, {45, 20}, {30, 20}, {40, 20}}})
    for (const float width : {3.0f, 8.0f}) {
      const auto is = stroked(through, width), should = shares::near_to(through, width, wide, high);
      CHECK(farthest(is, should) < 0.35);
      check_near(sum(is), sum(should), 0.02 * sum(should));
    }
}

TEST_CASE("raster: upright sides of a line, a flat end and an area lie where told, to 1/500") {
  for (const float across : {20.0f, 20.3f, 20.64f, 20.9f})
    for (const float width : {0.5f, 1.0f, 3.3f}) {
      const float from = across - width / 2, to = across + width / 2;
      const places top{{from, 5}, {to, 5}}, bottom{{from, 35}, {to, 35}};
      for (const auto& out : {stroked({{across, -5}, {across, 45}}, width, raster::ends::flat),
                              stroked({{from, 20.5f}, {to, 20.5f}}, 6, raster::ends::flat),
                              covered([&](raster::shape& of) { of.between(top, bottom); })})
        for (int x = 15; x < 25; ++x) {
          const double left = std::max(double{from}, double(x));
          const double should = std::max(0.0, std::min(double{to}, x + 1.0) - left);
          check_near(double{out[static_cast<std::size_t>(20 * wide + x)]}, should, 1 / 500.0);
        }
    }
}

TEST_CASE("raster: round ends nearer to each other than one sees make a whole line") {
  const places level{{5, 20}, {55, 20}};
  const auto whole = stroked(level, 20);
  CHECK(stroked(level, 20, round_ends, {1, 0.8f}) == whole); // a notch of 1/125 of a pixel
  const auto notched = stroked(level, 20, round_ends, {1, 6});
  CHECK(farthest(notched, whole) > 0.2);
  // So a line as wide as they come has no more edges than its length asks for.
  CHECK(edges_of(level, 30000, round_ends, {1, 1}) < 10000);
}

TEST_CASE("raster: a stroke that begins without a direction goes to where it leads") {
  // From an end, four times as far to the second place as to the third gives none.
  const places through{{10, 20}, {20, 20}, {50, 20}};
  const auto is = stroked(through, 6, raster::ends::flat);
  check_near(sum(is), 240, 0.5);
  CHECK_EQ(is[20 * wide + 9], 0.0f);
  CHECK_EQ(is[20 * wide + 10], 1.0f);
}

TEST_CASE("raster: thousands of places within a pixel are drawn, with a step for each") {
  std::mt19937 random(9);
  places through;
  for (int i = 0; i < 3000; ++i)
    through.push_back({30 + static_cast<float>(random() % 1000) / 1000,
                       20 + static_cast<float>(random() % 1000) / 1000});
  const auto is = stroked(through, 6);
  CHECK_EQ(is[20 * wide + 30], 1.0f);
  // Between a disk of the width and one that is a pixel's diagonal wider on each side.
  CHECK(sum(is) > 3.14159 * 9);
  CHECK(sum(is) < 3.14159 * 4.5 * 4.5);
  // All but the last equal: looking past them does not take a step for each pair.
  places equal(60000, {30, 20});
  equal.push_back({30.01f, 20});
  const auto before = std::clock();
  check_near(sum(stroked(equal, 6)), 3.14159 * 9, 0.6);
  CHECK(std::clock() - before < CLOCKS_PER_SEC); // of the processor's time
}

TEST_CASE("raster: dashes shorter than a pixel keep their share, in a bounded number") {
  const places level{{0, 20}, {60, 20}};
  const auto fine = stroked(level, 4, raster::ends::flat, {1e-9f, 3e-9f});
  check_near(sum(fine), 60 * 4 / 4.0, 4);
  CHECK(edges_of(level, 4, raster::ends::flat, {1e-9f, 3e-9f}) < 1000);
  // A dash or a gap that is none makes a whole line; so does what is no number.
  const auto whole = stroked(level, 4, raster::ends::flat);
  for (const raster::dashes pattern :
       {raster::dashes{5, 0}, raster::dashes{0, 5}, raster::dashes{no_number, 5},
        raster::dashes{5, no_number}, raster::dashes{-5, 5}, raster::dashes{endless, 1}})
    CHECK(stroked(level, 4, raster::ends::flat, pattern) == whole);
}

TEST_CASE("raster: dashes far beyond the window are not drawn one by one, and those in it are") {
  // A pattern of 8, 40 pixels long in the picture; from the left by a way that has no end of it.
  const places near{{-8, 10}, {-8 + 100, 10}};
  const places far{{-120000, 100}, {-8, 10}, {-8 + 100, 10}};
  CHECK(edges_of({{-120000, 5000}, {-100000, 5000}, {120000, 5000}}, 2, raster::ends::flat,
                 {1, 1}) < 1000);
  CHECK(edges_of(far, 2, raster::ends::flat, {5, 3}) < 6000);
  // The pattern goes on over what was skipped: as many pixels are covered as in a whole number of
  // patterns.
  const places level{{-100000, 10}, {-1000, 10}, {100, 10}};
  const auto out = stroked(level, 2, raster::ends::flat, {5, 3});
  check_near(sum(out), 60 * 2 * 5 / 8.0, 4);
  check_near(sum(stroked(near, 2, raster::ends::flat, {5, 3})), 60 * 2 * 5 / 8.0, 4);
  // One that begins 3000 patterns before the picture has a dash from 0 to 5, a gap to 8, ...; and
  // those that begin some pixels sooner.
  for (std::size_t sooner = 0; sooner < 8; ++sooner) {
    const auto same = stroked({{-24000 - static_cast<float>(sooner), 10}, {120, 10}}, 2,
                              raster::ends::flat, {5, 3});
    for (std::size_t x = 0; x < wide; ++x)
      if (const std::size_t at = (x + sooner) % 8; at == 2 || at == 6)
        check_near(double{same[10 * wide + x]}, at == 2 ? 1 : 0, 0.01);
  }
  // Forty times one that is straight, of whose 120,000 dashes 30 are in the picture.
  const auto start = std::clock();
  for (int i = 0; i < 40; ++i)
    CHECK(edges_of({{-120000, 10}, {120000, 10}}, 1, round_ends, {1, 1}) > 0);
  CHECK(std::clock() - start < CLOCKS_PER_SEC); // of the processor's time
  // Two hundred ways of a quarter of a million dashes each.
  places ways;
  for (int i = 0; i < 200; ++i)
    ways.push_back({i % 2 == 0 ? -120000.0f : 120000.0f, 5000});
  const auto before = std::clock();
  CHECK_EQ(sum(stroked(ways, 2, raster::ends::flat, {0.5f, 0.5f})), 0.0);
  CHECK(std::clock() - before < CLOCKS_PER_SEC); // of the processor's time
}

TEST_CASE("raster: a window with sides that are no numbers is the picture's, one inside out has "
          "nothing") {
  const auto in = [](const raster::window& window) {
    return covered([&](raster::shape& of) {
      of.clip(window);
      of.stroke(slope, 5);
      of.stroke(places{{20, -20}, {30, 60}}, 2); // beyond it above and below
    });
  };
  const auto all = in({0, 0, wide, high});
  CHECK(in({no_number, no_number, no_number, no_number}) == all);
  CHECK(in({-endless, -5, endless, 1e30f}) == all);
  CHECK_EQ(sum(in({40, 0, 20, high})), 0.0);
  CHECK_EQ(sum(in({0, 30, wide, 10})), 0.0);
  CHECK_EQ(sum(in({1e30f, 0, endless, high})), 0.0);
  CHECK_EQ(sum(in({0, 0, -7, high})), 0.0);
}

TEST_CASE("raster: heights that are no numbers give a wrong picture, and nothing outside of it") {
  // No shape has such edges, so they are put into its memory.
  const float odd[] = {endless, -endless, no_number, 3.4e38f, -3.4e38f, 1e30f, 0, 1e-38f, 9.5f};
  std::mt19937 random(1);
  const auto eighths = [&random](unsigned most) {
    return static_cast<float>(random() % (8 * most)) / 8;
  };
  constexpr std::size_t before = 64; // bytes of the memory that are not the shape's, and behind it
  std::vector<std::byte> memory;
  for (int round = 0; round < 20000; ++round) {
    const int side = 1 + static_cast<int>(random() % 12),
              lines = 1 + static_cast<int>(random() % 45);
    raster::shape of(side, side);
    const auto draw = [&] {
      for (int i = 0; i < lines; ++i)
        of.stroke(places{{-1, 2}, {40, 3}}, 1);
    };
    draw();
    const std::size_t bytes = of.bytes();
    memory.assign(bytes + 2 * before, std::byte{0x5a});
    of.use(side, side, std::span(memory).subspan(before, bytes));
    if (round % 3 == 0)
      of.clip({0.5f, 0.25f, static_cast<float>(side) - 0.25f, static_cast<float>(side) - 0.5f});
    draw();
    for (auto& each : raster::sweep_parts::edges(of)) {
      const auto any = [&] { return random() % 3 ? eighths(12) : odd[random() % std::size(odd)]; };
      const float from = eighths(12), down = any(), gains = any();
      each = {from, from + 0.125f + eighths(5), down, gains, random() % 2 ? 1 : -1, each.next};
    }
    for (raster::sweep column(of); column.next();) {
      const auto& rows = column.rows();
      REQUIRE((rows.first >= 0 && rows.end <= side));
      for (int y = rows.first; y < rows.end; ++y)
        REQUIRE((column.share(y) >= 0 && column.share(y) <= 1)); // which no NaN is
    }
    const auto untouched = [](std::byte each) { return each == std::byte{0x5a}; };
    REQUIRE(std::ranges::all_of(std::span(memory).first(before), untouched));
    REQUIRE(std::ranges::all_of(std::span(memory).last(before), untouched));
  }
}

TEST_CASE("raster: a picture without pixels has nothing, and one of a wrong size panics") {
  for (const auto& [width, height] : {std::pair{0, 0}, std::pair{0, 40}, std::pair{60, 0}}) {
    drawn it(width, height, [](raster::shape& of) { of.stroke(slope, 5, round_ends); });
    CHECK(it.of.fits());
    CHECK(raster::each_pixel(it.of, [](int, int, float) { CHECK(false); }));
  }
  CHECK(raster::shape().bytes() >= raster::bytes_for(0, 0, 0));
  CHECK(vtr::testing::panics([] { raster::shape of(-1, 5); }));
  CHECK(vtr::testing::panics([] { raster::shape of(5, -1); }));
  CHECK(vtr::testing::panics([] { raster::shape of(raster::most_side + 1, 5); }));
  CHECK(vtr::testing::panics([] { raster::shape of(5, raster::most_side + 1); }));
}

TEST_CASE("raster: the largest picture has its last pixel") {
  constexpr int most = raster::most_side;
  const auto end = static_cast<float>(most);
  drawn it(most, 3, [&](raster::shape& of) { of.stroke(places{{0, 2.5f}, {end, 2.5f}}, 1); });
  double all = 0;
  int last = 0;
  CHECK(raster::each_pixel(it.of, [&](int x, int y, float share) {
    CHECK_EQ(y, 2);
    last = x;
    all += double{share};
  }));
  CHECK_EQ(last, most - 1);
  check_near(all, double{most}, 0.01);
}
