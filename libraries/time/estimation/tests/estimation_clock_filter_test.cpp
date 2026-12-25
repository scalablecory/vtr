#include <cmath>
#include <initializer_list>
#include <limits>
#include <random>

#include <vtr/estimation/clock_filter.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using estimation::clock_filter;
using estimation::reading;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr double infinite = std::numeric_limits<double>::infinity();

clock_filter over_a_network() {
  return clock_filter({.kind = estimation::plain_crystal,
                       .offset_within = timebase::s(1),
                       .rate_within = timebase::per_million(100)});
}
timebase::offset ahead(double seconds) { return timebase::ahead(timebase::s(seconds)); }
double found(const clock_filter& clock) { return clock.now().ahead().seconds(); }

bool close(double got, double want, double scale) { return std::fabs(got - want) <= 1e-11 * scale; }
} // namespace

TEST_CASE("the filter gives what 50 digits give") {
  struct row {
    double seconds, seen, jitter, offset, rate, offset_variance, rate_variance;
  };
  const row rows[] = {
#include "clock_filter_golden.inc"
  };
  auto clock = over_a_network();
  for (const row& each : rows) {
    clock.pass(timebase::s(each.seconds));
    CHECK(clock.add(ahead(each.seen), {.jitter = timebase::s(each.jitter)}) == reading::used);
    const double sigma = std::sqrt(each.offset_variance);
    const double rate_sigma = std::sqrt(each.rate_variance);
    CHECK(close(found(clock), each.offset, sigma + each.offset));
    CHECK(close(clock.rate().fast().fraction(), each.rate, rate_sigma));
    CHECK(close(clock.within().seconds(), 2 * sigma, 2 * sigma));
    CHECK(close(clock.rate_within().fraction(), 2 * rate_sigma, 2 * rate_sigma));
  }
  CHECK_EQ(clock.left_out(), 0u);
}

TEST_CASE("the truth is within what it says 19 times in 20, with readings and without") {
  std::mt19937_64 bits(5);
  const auto normal = [&bits] {
    double sum = 0;
    for (int i = 0; i < 12; ++i)
      sum += double(bits() >> 11) * 0x1p-53;
    return sum - 6;
  };
  const auto kind = estimation::plain_crystal;
  int early = 0, late = 0, alone = 0, rates = 0;
  constexpr int clocks = 2000;
  for (int i = 0; i < clocks; ++i) {
    auto clock = over_a_network();
    double off = 0.5 * normal(), rate = 5e-5 * normal();
    const auto holds = [&] { return std::fabs(found(clock) - off) <= clock.within().seconds(); };
    for (int minute = 0; minute <= 120; ++minute) {
      if (minute <= 60) // then the network is down for an hour
        clock.add(ahead(off + 0.005 * normal()), {.jitter = timebase::ms(5)});
      early += minute == 3 && holds() ? 1 : 0;
      late += minute == 60 && holds() ? 1 : 0;
      alone += minute == 120 && holds() ? 1 : 0;
      if (minute == 60)
        rates += std::fabs(clock.rate().fast().fraction() - rate) <= clock.rate_within().fraction();
      // One minute of the clock model, exactly: the two noises of a step go together.
      const double t = 60, a = normal(), b = normal();
      const double turned = std::sqrt(kind.q2 * t);
      off +=
          rate * t + turned * t * (a / 2 + b / std::sqrt(12.0)) + std::sqrt(kind.q1 * t) * normal();
      rate += turned * a;
      clock.pass(timebase::s(60));
    }
  }
  // 95.4% is what two standard deviations hold; 1.5 more or less are three of the count's own.
  for (const int held : {early, late, alone, rates})
    CHECK(held > clocks * 0.939 && held < clocks * 0.969);
}

TEST_CASE("a clock that was set is found with the eighth reading that says so") {
  auto clock = over_a_network();
  for (int minute = 0; minute < 100; ++minute) {
    CHECK(clock.add(ahead(0.001), {.jitter = timebase::ms(5)}) == reading::used);
    clock.pass(timebase::s(60));
  }
  for (int i = 0; i < 7; ++i) {
    CHECK(clock.add(ahead(1), {.jitter = timebase::ms(5)}) == reading::left_out);
    CHECK(std::fabs(found(clock)) < 0.01);
    clock.pass(timebase::s(60));
  }
  CHECK(clock.add(ahead(1), {.jitter = timebase::ms(5)}) == reading::started_again);
  CHECK_EQ(clock.left_out(), 7u);
  CHECK_EQ(found(clock), 1.0);
  CHECK(std::fabs(clock.within().ms() - 10) < 1e-9); // twice the one reading's
  CHECK(std::fabs(clock.rate_within().fraction() - 1e-4) < 1e-15);
  // It counts from none again.
  clock.pass(timebase::s(60));
  CHECK(clock.add(ahead(3), {.jitter = timebase::ms(5)}) == reading::left_out);
  CHECK(clock.add(ahead(1), {.jitter = timebase::ms(5)}) == reading::used);
}

TEST_CASE("readings that cannot be are left out as long as a good one comes in between") {
  auto clock = over_a_network();
  for (int i = 0; i < 100; ++i) {
    const bool wild = i > 20 && i % 8 != 0;
    CHECK(clock.add(ahead(wild ? 5 : 0), {.jitter = timebase::ms(5)}) ==
          (wild ? reading::left_out : reading::used));
    clock.pass(timebase::s(60));
  }
  CHECK(std::fabs(found(clock)) < 0.001);
  CHECK_EQ(clock.left_out(), 69u);
}

TEST_CASE("the limit is five standard deviations of what is expected") {
  auto clock = over_a_network(); // half a second and 5 ms: 0.500025 s
  const double limit = 5 * std::sqrt(0.25 + 25e-6);
  CHECK(clock.add(ahead(limit * 1.0001), {.jitter = timebase::ms(5)}) == reading::left_out);
  CHECK(clock.add(ahead(limit * 0.9999), {.jitter = timebase::ms(5)}) == reading::used);
}

TEST_CASE("a reading that is no number is left out and tells nothing") {
  auto clock = over_a_network();
  clock.add(ahead(0), {.jitter = timebase::ms(5)});
  const double before = clock.within().seconds();
  int tried = 0;
  const auto refused = [&](double seconds, double jitter) {
    ++tried;
    return clock.add(ahead(seconds), {.jitter = timebase::s(jitter)}) == reading::left_out;
  };
  for (int i = 0; i < 4; ++i) { // more than eight in a row, and it does not start again
    CHECK(refused(no_number, 0.005));
    CHECK(refused(infinite, 0.005));
    CHECK(refused(-infinite, 0.005));
    CHECK(refused(0, 0));
    CHECK(refused(0, -1));
    CHECK(refused(0, no_number));
    CHECK(refused(0, 1e-200)); // its square is zero
    CHECK(refused(0, 1e200));  // and this one's infinite
  }
  CHECK_EQ(clock.left_out(), std::uint64_t(tried));
  CHECK_EQ(clock.within().seconds(), before);
  CHECK(clock.add(ahead(0), {.jitter = timebase::ms(5)}) == reading::used);
}

TEST_CASE("a time that cannot pass is refused and counted") {
  auto clock = over_a_network();
  clock.add(ahead(0), {.jitter = timebase::ms(5)});
  const double before = clock.within().seconds();
  for (const double seconds : {-1.0, no_number, infinite})
    clock.pass(timebase::s(seconds));
  CHECK_EQ(clock.refused(), 3u);
  CHECK_EQ(clock.within().seconds(), before);
  clock.pass(timebase::s(0)); // allowed, and nothing changes
  CHECK_EQ(clock.refused(), 3u);
  CHECK_EQ(clock.within().seconds(), before);
  clock.pass(timebase::s(60));
  CHECK(clock.within().seconds() > before);
}

TEST_CASE("a clock that is known exactly, or that never changes, is no configuration") {
  using timebase::per_million;
  using timebase::s;
  const auto valid = [](estimation::clock_noise kind, double offset, double rate) {
    return estimation::clock_filter_config{
        .kind = kind, .offset_within = s(offset), .rate_within = per_million(rate)}
        .valid();
  };
  const auto kind = estimation::plain_crystal;
  CHECK(valid(kind, 1, 100));
  CHECK(valid({.q1 = 1e-10}, 1, 100));
  CHECK(valid({.q2 = 1e-15}, 1, 100));
  CHECK(!valid(kind, 0, 100));
  CHECK(!valid(kind, 1, 0));
  CHECK(!valid(kind, no_number, 100));
  CHECK(!valid(kind, 1, infinite));
  CHECK(!valid({}, 1, 100));
  CHECK(!valid({.q1 = -1e-10, .q2 = 1}, 1, 100));
  CHECK(!valid({.q1 = 1, .q2 = -1e-15}, 1, 100));
  CHECK(!valid({.q1 = no_number, .q2 = 1e-15}, 1, 100));
  CHECK(testing::panics([] {
    clock_filter({.kind = estimation::plain_crystal,
                  .offset_within = timebase::s(0),
                  .rate_within = timebase::per_million(100)});
  }));
  CHECK(testing::panics([] {
    clock_filter({.kind = estimation::clock_noise{},
                  .offset_within = timebase::s(1),
                  .rate_within = timebase::per_million(100)});
  }));
}
