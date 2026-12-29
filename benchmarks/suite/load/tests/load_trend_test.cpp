// What is named in the course of a long run, and how often: first courses without chance in them,
// then hundreds of made-up runs of each kind, healthy and ill, with fixed seeds. The bounds on how
// often stand beside each kind.
#include "../trend.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

namespace {

constexpr load::allowed_rise may = {.steady = 0.03, .late = 0.05};
constexpr double mb = 1e6;

// The value of each piece of a run, by its number.
template <class Value>
std::vector<double> each_of(Value value, std::size_t pieces = 60) {
  std::vector<double> out;
  for (std::size_t i = 0; i < pieces; ++i)
    out.push_back(value(static_cast<double>(i)));
  return out;
}
double saw(double i, double height, int period = 5) {
  return height * static_cast<double>(static_cast<int>(i) % period);
}
bool near(double a, double b) { return std::abs(a - b) < 1e-6 * std::max(std::abs(b), 1.0); }

class dice {
public:
  explicit dice(std::uint64_t seed) : source_(seed) {}
  // From 0 to 1.
  double part() {
    std::uint64_t bits = 0;
    (void)source_.fill(std::as_writable_bytes(std::span(&bits, 1)));
    return static_cast<double>(bits >> 11) * 0x1p-53;
  }
  // Near enough to the normal distribution: the sum of twelve.
  double normal() {
    double sum = -6;
    for (int i = 0; i < 12; ++i)
      sum += part();
    return sum;
  }

private:
  vtr::random::seeded_source source_;
};

constexpr int runs = 300;

// How many of the made-up runs have something that is named.
template <class Make, class Judge>
int named(Make make, Judge judge) {
  int out = 0;
  for (int i = 0; i < runs; ++i) {
    dice from(static_cast<std::uint64_t>(i) + 1);
    out += judge(make(from)) ? 1 : 0;
  }
  return out;
}

// Times that become longer by a part over the run, that vary by another, each like its neighbour
// by `alike`, and in which every fifteenth piece takes longer by `pause`.
struct times {
  double slower = 0, vary = 0.01, alike = 0, pause = 0;
  std::vector<double> operator()(dice& from) const {
    const int phase = static_cast<int>(from.part() * 15);
    double off = 0;
    return each_of([&](double i) {
      off = alike * off + from.normal() * vary * std::sqrt(1 - alike * alike);
      return (1 + slower * i / 60) * (1 + off) *
             (static_cast<int>(i) % 15 == phase ? 1 + pause : 1);
    });
  }
};
bool slower(const std::vector<double>& each) { return load::rose(each, may).up.has_value(); }

// Bytes that a server holds: what stays, what each run adds, and what goes up until it is
// collected.
struct memory {
  double stays = 0, adds = 0, garbage = 0;
  int period = 5;
  double step = 0, step_at = 0;       // once, before this piece
  double fills = 0, fills_within = 1; // pools, by e in so many pieces
  std::vector<double> operator()(dice& from) const {
    const int phase = static_cast<int>(from.part() * period);
    return each_of([&](double i) {
      return stays + adds * i / 60 +
             garbage * static_cast<double>((static_cast<int>(i) + phase) % period) / period +
             (i >= step_at ? step : 0) + fills * (1 - std::exp(-i / fills_within)) +
             from.normal() * 0.002 * stays;
    });
  }
};
bool grew(const std::vector<double>& each) {
  const load::trend its = load::grows(each, mb, 0.01);
  return its.up && !its.fades;
}

} // namespace

TEST_CASE("load: what stays the same or only goes up and down has not risen") {
  CHECK(!load::rose(each_of([](double) { return 5.0; }), may).up);
  CHECK(!load::rose(each_of([](double i) { return 100 + saw(i, 10); }), may).up);
  // The first quarter is no part of it.
  CHECK(!load::rose(each_of([](double i) { return i < 15 ? 50.0 : 100.0; }), may).up);
  CHECK(!load::rose(each_of([](double i) { return 200 - i; }), may).up);
  CHECK(!load::rose(each_of([](double) { return 0.0; }), may).up);
  CHECK_EQ(load::rose(each_of([](double) { return 0.0; }), may).unseen, 0.0);
}

TEST_CASE("load: a value that rose all through a run is told by its line, over the whole run") {
  // 0.1 for each of 60 pieces, and the first one is at 100.05 in its middle.
  const auto up = load::rose(each_of([](double i) { return 100.05 + i / 10; }), may).up;
  REQUIRE(up);
  CHECK(up->by_line);
  CHECK(near(up->before, 100.0));
  CHECK(near(up->after, 106.0));
  CHECK(!load::rose(each_of([](double i) { return 100 + 0.04 * i; }), may).up); // 2.4 %
  CHECK(!load::rose({}, may).up);
  CHECK(!load::rose(each_of([](double i) { return 100 + i; }, 11), may).up); // too few pieces
  CHECK(load::rose(each_of([](double i) { return 100 + i; }, 12), may).up.has_value());
}

TEST_CASE("load: a value that rose only at the end is told by its quarters") {
  CHECK(!load::rose(each_of([](double i) { return i < 45 ? 100.0 : 104.0; }), may).up);
  const auto up = load::rose(each_of([](double i) { return i < 45 ? 100.0 : 106.0; }), may).up;
  REQUIRE(up);
  CHECK(!up->by_line);
  CHECK_EQ(up->before, 100.0);
  CHECK_EQ(up->after, 106.0);
  // More than so much, but one piece of the second quarter had it too.
  CHECK(!load::rose(each_of([](double i) { return i == 20 || i >= 45 ? 106.0 : 100.0; }), may).up);
}

TEST_CASE("load: what is held grows when its lowest points rise to the end") {
  const auto line = load::grows(each_of([](double i) { return 100 + i; }), 10, 0);
  REQUIRE(line.up);
  CHECK(!line.fades);
  CHECK(near(line.up->after - line.up->before, 60));
  CHECK(!load::grows(each_of([](double i) { return 100 + i; }), 61, 0).up);
  CHECK(!load::grows(each_of([](double i) { return 100 + i; }), 10, 0.6).up);
  // A program that collects its garbage, with what it does not find and without.
  CHECK(load::grows(each_of([](double i) { return 100 + i + saw(i, 30); }), 10, 0).up.has_value());
  CHECK(!load::grows(each_of([](double i) { return 100 + saw(i, 30); }), 10, 0).up);
  CHECK(!load::grows(each_of([](double i) { return 200 - i; }), 10, 0).up);
  // It collects later and later, and always down to the same.
  CHECK(!load::grows(each_of([](double i) { return 100 + saw(i, 1) * i; }), 10, 0).up);
  // A heap that took more in the later half alone, in five pieces each.
  constexpr std::array<double, 12> took = {0, 0, 0, 0, 0, 0, 0, 2, 3, 5, 4, 5};
  const auto later = [&](double i) { return 100 + 10 * took[static_cast<std::size_t>(i) / 5]; };
  CHECK(!load::grows(each_of(later), 10, 0).up);
  // One step, wherever it is.
  for (int at = 1; at < 60; ++at)
    CHECK(!load::grows(each_of([&](double i) { return i < at ? 100.0 : 130.0; }), 10, 0).up);
  CHECK(!load::grows(each_of([](double i) { return 100 + i; }, 11), 1, 0).up);
}

TEST_CASE("load: a rise near the end alone is told as late, and one before it is not") {
  // Of times: in the last six pieces of sixty, each beyond all before.
  const auto rises = [](int at, double to) {
    return load::rose(each_of([&](double i) { return i < at ? 100 + saw(i, 1) : to + saw(i, 1); }),
                      may);
  };
  const load::trend slow = rises(54, 120);
  CHECK(!slow.up);
  REQUIRE(slow.late);
  CHECK_EQ(slow.late->before, 102.0);
  CHECK(!rises(55, 120).late);   // too short a while
  CHECK(!rises(54, 103).late);   // one before was as slow
  CHECK(!rises(54, 104.5).late); // under a twentieth in the middle
  CHECK(!rises(45, 120).late);   // named by its quarter
  CHECK(rises(45, 120).up.has_value());
  const auto twice = [](double i) { return i < 45 ? 100.0 : i < 54 ? 120.0 : 130.0; };
  CHECK(load::rose(each_of(twice), may).up.has_value());
  CHECK(!load::rose(each_of(twice), may).late);
  CHECK(!rises(60, 120).late);

  // Of what is held: one step in the later half, and growth that began there.
  const auto step = [](int at) {
    return load::grows(each_of([&](double i) { return i < at ? 100.0 : 130.0; }), 10, 0);
  };
  REQUIRE(step(55).late);
  CHECK_EQ(step(55).late->before, 100.0);
  CHECK_EQ(step(55).late->after, 130.0);
  CHECK(step(40).late.has_value());
  CHECK(!step(56).late);
  CHECK(!step(35).late); // in the earlier half, and no more since
  const auto began =
      load::grows(each_of([](double i) { return i < 40 ? 100.0 : 100 + 3 * (i - 39); }), 10, 0);
  CHECK(!began.up);
  CHECK(began.late.has_value());
  CHECK(!load::grows(each_of([](double i) { return 100 + i; }), 10, 0).late); // it is named
  CHECK(!load::grows(each_of([](double i) { return 100 + saw(i, 30); }), 10, 0).late);
  // By chance hardly ever.
  const auto late = [](const std::vector<double>& each) {
    return load::rose(each, may).late.has_value();
  };
  CHECK_EQ(named(times{}, late), 0);
  CHECK(named(times{.vary = 0.1, .alike = 0.7}, late) <= 3);
}

TEST_CASE("load: growth that slows down is told as that, and not as growth to the end") {
  const auto filling =
      load::grows(each_of([](double i) { return 100 + 100 * (1 - std::exp(-i / 20)); }), 5, 0.01);
  REQUIRE(filling.up);
  CHECK(filling.fades);
  // It grew, and was full in the third quarter.
  CHECK(!load::grows(each_of([](double i) { return i < 32 ? 100 + i : 132.0; }), 9, 0).up);
}

TEST_CASE("load: an even slowdown of a twentieth is named in nearly all runs, and none in few") {
  // Steady times.
  CHECK_EQ(named(times{}, slower), 0);
  CHECK(named(times{.slower = 0.05}, slower) >= 290);
  // A database that writes its pages out every fifteenth piece.
  CHECK(named(times{.alike = 0.6, .pause = 0.15}, slower) <= 6);
  CHECK(named(times{.slower = 0.05, .alike = 0.6, .pause = 0.15}, slower) >= 250);
  // Times that vary much, and each piece like the one before it.
  CHECK(named(times{.vary = 0.03, .alike = 0.7}, slower) <= 15);
  CHECK(named(times{.vary = 0.1, .alike = 0.7}, slower) <= 30);
}

TEST_CASE("load: a rise of what may have gone unseen is seen in most runs") {
  // Of each run its own number is asked for: the same run, with a rise of so much.
  const auto seen_of = [](times each, double part) {
    int out = 0;
    for (int i = 0; i < runs; ++i) {
      const auto seed = static_cast<std::uint64_t>(i) + 1;
      dice from(seed);
      each.slower = 0;
      each.slower = part * load::rose(each(from), may).unseen;
      dice again(seed);
      out += slower(each(again)) ? 1 : 0;
    }
    return out;
  };
  for (const double vary : {0.01, 0.03, 0.1}) {
    CHECK(seen_of({.vary = vary}, 1) >= runs * 9 / 10);
    CHECK(seen_of({.vary = vary, .alike = 0.5}, 1) >= runs * 8 / 10);
    CHECK(seen_of({.vary = vary}, 0.3) <= runs * 2 / 10); // else the number is far too careful
  }
  CHECK_EQ(load::rose(each_of([](double) { return 5.0; }), may).unseen, 1.5 * 0.03);
}

TEST_CASE("load: a leak of what may have gone unseen is seen in most runs") {
  for (const double garbage : {0.0, 60 * mb}) {
    int seen = 0, seen_less = 0;
    double most = 0;
    for (int i = 0; i < runs; ++i) {
      const auto seed = static_cast<std::uint64_t>(i) + 1;
      memory its{.stays = 200 * mb, .garbage = garbage, .period = 4};
      dice from(seed);
      const double told = load::grows(its(from), mb, 0.01).unseen;
      most = std::max(most, told);
      its.adds = told;
      dice again(seed);
      seen += grew(its(again)) ? 1 : 0;
      its.adds = 0.3 * told;
      dice third(seed);
      seen_less += grew(its(third)) ? 1 : 0;
    }
    CHECK(seen >= runs * 8 / 10);
    CHECK(seen_less <= runs * 2 / 10);
    CHECK(garbage == 0.0 || most > 1.5 * 2 * mb * 1.3); // the noise is in it, and not only the 1 %
  }
}

TEST_CASE("load: a slow leak is named also below a saw tooth, and a healthy heap hardly ever") {
  CHECK_EQ(named(memory{.stays = 20 * mb}, grew), 0);
  CHECK_EQ(named(memory{.stays = 200 * mb, .garbage = 60 * mb, .period = 4}, grew), 0);
  CHECK_EQ(named(memory{.stays = 200 * mb, .garbage = 60 * mb, .period = 9}, grew), 0);
  CHECK_EQ(named(memory{.stays = 200 * mb, .garbage = 60 * mb, .period = 25}, grew), 0);
  CHECK_EQ(named(memory{.stays = 200 * mb, .step = 30 * mb, .step_at = 46}, grew), 0);
  CHECK_EQ(named(memory{.stays = 200 * mb, .step = 30 * mb, .step_at = 30}, grew), 0);
  CHECK_EQ(named(memory{.stays = 200 * mb, .fills = 100 * mb, .fills_within = 20}, grew), 0);
  // Collected once in three quarters of the run: that can look like a leak, and is told as such.
  CHECK(named(memory{.stays = 200 * mb, .garbage = 60 * mb, .period = 45}, grew) <= 45);

  CHECK(named(memory{.stays = 20 * mb, .adds = 2 * mb}, grew) >= 295);
  CHECK(named(memory{.stays = 2000 * mb, .adds = 40 * mb}, grew) >= 250);
  CHECK(named(memory{.stays = 2000 * mb, .adds = 80 * mb}, grew) >= 295);
  CHECK(named(memory{.stays = 200 * mb, .adds = 20 * mb, .garbage = 60 * mb, .period = 4}, grew) >=
        295);
  // Between two collections it cannot be told apart from them so well.
  CHECK(named(memory{.stays = 200 * mb, .adds = 60 * mb, .garbage = 60 * mb, .period = 9}, grew) >=
        180);
}
