// stability::steadiness and stability::left_alone: equal to the estimators beneath them, right
// with holes in the record, and how often the range that they give holds the truth.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <vector>

#include <vtr/stability/history.hpp>
#include <vtr/stability/holdover.hpp>
#include <vtr/stability/left_alone.hpp>
#include <vtr/stability/steadiness.hpp>
#include <vtr/stability/streaming.hpp>
#include <vtr/testing/testing.hpp>

#include "series.hpp"

namespace {

namespace stability = vtr::stability;
namespace timebase = vtr::timebase;
using timebase::ahead;
using timebase::s;

constexpr auto each_second = stability::steadiness_config{.sample_every = s(1)};
constexpr std::int64_t second = 1'000'000'000'000; // ps

using record = std::vector<std::optional<std::int64_t>>; // ps; nothing: a hole

// The definition, straight: every difference of three readings that are there.
std::optional<double> defined(const record& x, std::size_t m) {
  long double sum = 0;
  std::size_t terms = 0;
  for (std::size_t j = 2 * m; j < x.size(); ++j)
    if (x[j] && x[j - m] && x[j - 2 * m]) {
      const auto d = static_cast<long double>(*x[j] - 2 * *x[j - m] + *x[j - 2 * m]);
      sum += d * d;
      ++terms;
    }
  if (terms == 0)
    return std::nullopt;
  const long double tau = static_cast<long double>(m) * second;
  return static_cast<double>(std::sqrt(sum / (2 * tau * tau * static_cast<long double>(terms))));
}

template <class Clock>
void give(Clock& clock, const std::optional<std::int64_t>& ps) {
  if (ps)
    clock.add(ahead(timebase::ps(static_cast<double>(*ps))));
  else
    clock.skip();
}

record with_holes(std::size_t n) {
  record x;
  for (const std::int64_t ps : stability_test::series(5, n, 3, -100'000))
    x.emplace_back(ps);
  for (std::size_t i = 40; i < n; i += 173)
    x[i].reset();
  for (std::size_t i = 700; i < 730; ++i)
    x[i].reset();
  return x;
}

} // namespace

TEST_CASE("steadiness: without a hole it is adev, to the bit") {
  const auto x = stability_test::series(1, 5000, 1, 123'456'789);
  stability::steadiness<1000> clock(each_second);
  std::array<stability::history<>::entry, 2048> storage;
  stability::history<> history(storage);
  stability::adev<4> plain({1, 10, 100, 1000}, static_cast<std::uint64_t>(second));
  for (std::size_t i = 0; i < x.size(); ++i) {
    clock.add(ahead(timebase::ps(static_cast<double>(x[i]))));
    history.push(x[i]);
    plain.update(history);
    if (i % 611 != 0 && i + 1 != x.size())
      continue;
    const auto table = clock.table();
    std::size_t have = 0;
    for (std::size_t k = 0; k < 4; ++k)
      if (const auto want = plain.deviation(k)) {
        REQUIRE(have < table.size());
        CHECK(table[have].deviation == *want);
        CHECK_EQ(table[have].terms, plain.terms(k));
        CHECK(table[have].low < *want && *want < table[have].high);
        ++have;
      }
    CHECK_EQ(table.size(), have);
  }
  CHECK_EQ(clock.count(), 5000u);
  CHECK_EQ(clock.skipped(), 0u);
  CHECK_EQ(clock.table()[3].span.seconds(), 1000.0);
}

TEST_CASE("steadiness: a hole costs the differences that need it, and no other") {
  const record x = with_holes(3000);
  stability::steadiness<100> clock({.sample_every = s(1)});
  std::uint64_t holes = 0;
  for (const auto& ps : x) {
    give(clock, ps);
    holes += !ps;
  }
  CHECK_EQ(clock.skipped(), holes);
  CHECK_EQ(clock.count(), 3000u);
  const auto table = clock.table();
  REQUIRE(table.size() == 3);
  std::size_t m = 1;
  for (const auto& line : table) {
    CHECK(std::fabs(line.deviation / *defined(x, m) - 1) < 1e-14);
    m *= 10;
  }
}

TEST_CASE("steadiness: a reading that is no number, or years off, is a hole") {
  stability::steadiness<1> clock(each_second), skipped(each_second);
  constexpr double odd[]{std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::infinity(), -1e9};
  for (int i = 0; i < 30; ++i) {
    const auto off = ahead(timebase::ns(i * i % 7));
    const bool hole = i == 9 || i == 15 || i == 21;
    clock.add(hole ? ahead(s(odd[static_cast<std::size_t>(i / 6 - 1)])) : off);
    hole ? skipped.skip() : skipped.add(off);
  }
  CHECK_EQ(clock.skipped(), 3u);
  CHECK(clock.table()[0].deviation == skipped.table()[0].deviation);
  CHECK_EQ(clock.table()[0].terms, 28u - 9u);
  clock.clear();
  CHECK_EQ(clock.table().size(), 0u);
  CHECK_EQ(clock.count(), 0u);
}

TEST_CASE("steadiness: the time between two readings scales the result") {
  CHECK(!(stability::steadiness_config{.sample_every = s(0)}.valid()));
  CHECK(!(stability::steadiness_config{.sample_every = s(-1)}.valid()));
  CHECK((stability::steadiness_config{.sample_every = timebase::ps(1)}.valid()));
  stability::steadiness<1> slow({.sample_every = s(10)}), fast({.sample_every = timebase::ms(1)});
  for (int i = 0; i < 100; ++i) {
    slow.add(ahead(timebase::ns(i % 2)));
    fast.add(ahead(timebase::ns(i % 2)));
  }
  // Off by 0 and 1 ns in turn: second differences of 2 ns, over the square root of 2.
  CHECK(std::fabs(slow.table()[0].deviation / (std::sqrt(2.0) * 1e-10) - 1) < 1e-14);
  CHECK(std::fabs(fast.table()[0].deviation / (std::sqrt(2.0) * 1e-6) - 1) < 1e-14);
  CHECK_EQ(slow.table()[0].span.seconds(), 10.0);
}

namespace {

// How often the range held the true deviation, over many short records of one kind of noise.
// Jitter: each reading is off by 1 ns. Steps: the rate jitters. Walk: the rate walks.
enum class noise : std::uint8_t { jitter, steps, walk };

double truly(noise kind, double m) { // over m seconds, of 1 ns each second
  switch (kind) {
  case noise::jitter:
    return 1e-9 * std::sqrt(3.0) / m;
  case noise::steps:
    return 1e-9 / std::sqrt(m);
  default:
    return 1e-9 * std::sqrt((2 * m * m + 1) / (6 * m));
  }
}

// Normal numbers by Box and Muller: std::normal_distribution gives others in each library.
class normal_numbers {
public:
  explicit normal_numbers(unsigned seed) : bits_(seed) {}
  double operator()() {
    const double far = std::sqrt(-2 * std::log(uniform()));
    return far * std::cos(2 * std::numbers::pi * uniform());
  }

private:
  double uniform() { return (static_cast<double>(bits_()) + 0.5) * 0x1p-32; }
  std::mt19937 bits_;
};

std::array<double, 3> share_inside(noise kind, int records, int length, double offset) {
  normal_numbers normal(static_cast<unsigned>(kind) + 1);
  std::array<int, 3> inside{};
  for (int r = 0; r < records; ++r) {
    stability::steadiness<100> clock(each_second);
    double phase = 0, rate = 0;
    for (int i = 0; i < length; ++i) {
      const double w = normal() * 1e-9;
      double off = w;
      if (kind == noise::steps)
        off = phase += w;
      if (kind == noise::walk) {
        off = phase += rate;
        rate += w;
      }
      clock.add(ahead(s(off + offset * i)));
    }
    std::size_t k = 0;
    for (const auto& line : clock.table()) {
      const double want = truly(kind, line.span.seconds());
      inside[k++] += line.low <= want && want <= line.high;
    }
  }
  std::array<double, 3> share{};
  for (std::size_t k = 0; k < 3; ++k)
    share[k] = static_cast<double>(inside[k]) / records;
  std::printf("  kind %d, %5d readings: %5.1f %% %5.1f %% %5.1f %%\n", static_cast<int>(kind),
              length, 100 * share[0], 100 * share[1], 100 * share[2]);
  return share;
}

} // namespace

TEST_CASE("steadiness: the range holds the truth 19 times in 20, for each kind of noise") {
  // Less than 95 of 100 by three standard deviations of the count is chance.
#ifdef VTR_FEWER_RECORDS // emulated (CMakeLists.txt)
  constexpr int records = 300;
  constexpr double enough = 0.91;
#else
  constexpr int records = 1000;
  constexpr double enough = 0.93;
#endif
  for (const noise kind : {noise::jitter, noise::steps, noise::walk}) {
    for (const int length : {400, 5000}) {
      const auto share = share_inside(kind, records, length, 0);
      for (const double one : share)
        CHECK(one >= enough);
    }
  }
  // A clock that is fast by a millionth, too: that is no noise.
  for (const double one : share_inside(noise::jitter, 200, 5000, 1e-6))
    CHECK(one >= 0.9);
}

TEST_CASE("left_alone: without a hole it is holdover, to the bit") {
  const auto x = stability_test::series(2, 3000, 2, 5'000);
  static stability::left_alone<200, 50> clock(
      {.sample_every = s(1), .after = {s(10), s(100), s(200)}});
  stability::holdover<3> plain(50, {10, 100, 200});
  std::array<stability::history<2>::entry, 256> storage;
  stability::history<2> history(storage);
  for (const std::int64_t ps : x) {
    clock.add(ahead(timebase::ps(static_cast<double>(ps))));
    history.push(ps);
    plain.update(history);
  }
  const auto table = clock.table();
  REQUIRE(table.size() == 3);
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(table[i].typical.ps() == timebase::ps(plain.mean_square(i)->sqrt_to_double()).ps());
    CHECK(table[i].worst.ps() == timebase::ps(plain.worst(i)->to_double()).ps());
    CHECK_EQ(table[i].tried, plain.trials(i));
  }
  CHECK_EQ(table[2].span.seconds(), 200.0);
}

TEST_CASE("left_alone: a loss next to a hole is not tried, and every other one is") {
  const record x = with_holes(1500);
  static stability::left_alone<30, 20> clock({.sample_every = s(1), .after = {s(30), s(1)}});
  for (const auto& ps : x)
    give(clock, ps);
  const auto table = clock.table();
  REQUIRE(table.size() == 2);
  for (const auto& line : table) {
    const auto h = static_cast<std::size_t>(line.span.seconds());
    long double squares = 0, worst = 0;
    std::uint64_t tried = 0;
    for (std::size_t last = 19; last + h < x.size(); ++last) { // the last reading before the loss
      bool whole = x[last + h].has_value();
      for (std::size_t j = last - 19; j <= last; ++j)
        whole = whole && x[j];
      if (!whole)
        continue;
      long double mean = 0, slope = 0;
      for (std::size_t j = 0; j < 20; ++j) {
        const auto v = static_cast<long double>(*x[last - 19 + j]);
        mean += v / 20;
        slope += v * (static_cast<long double>(j) - 9.5L) / 665; // the sum of (j - 9.5)^2
      }
      const long double off = static_cast<long double>(*x[last + h]) -
                              (mean + slope * (9.5L + static_cast<long double>(h)));
      squares += off * off;
      worst = std::fmax(worst, std::fabs(off));
      ++tried;
    }
    CHECK_EQ(line.tried, tried);
    const long double typical = std::sqrt(squares / static_cast<long double>(tried));
    CHECK(std::fabs(line.typical.ps() / static_cast<double>(typical) - 1) < 1e-10);
    CHECK(std::fabs(line.worst.ps() / static_cast<double>(worst) - 1) < 1e-10);
  }
  CHECK_EQ(clock.count(), 1500u);
  clock.clear();
  CHECK_EQ(clock.table().size(), 0u);
}

TEST_CASE("left_alone: times that it cannot answer are not valid") {
  using alone = stability::left_alone<200, 50>;
  CHECK((alone::config{.sample_every = s(1), .after = {s(200)}}.valid()));
  CHECK(!(alone::config{.sample_every = s(1), .after = {s(201)}}.valid()));
  CHECK(!(alone::config{.sample_every = s(1), .after = {s(0.4)}}.valid()));
  CHECK(!(alone::config{.sample_every = s(1), .after = {}}.valid()));
  CHECK(!(alone::config{.sample_every = s(0), .after = {s(1)}}.valid()));
}

TEST_CASE("holdover: a history that is too small says so, and a record can begin again") {
  std::array<stability::history<2>::entry, 64> small;
  std::array<stability::history<2>::entry, 128> large;
  stability::history<2> short_one(small), long_one(large);
  stability::holdover<2> in_short(20, {10, 60}), in_long(20, {10, 60}), fresh(20, {10, 60});
  const auto x = stability_test::series(3, 400, 1, 0);
  for (std::size_t i = 0; i < 200; ++i) {
    short_one.push(x[i]);
    in_short.update(short_one);
    long_one.push(x[i]);
    in_long.update(long_one);
    if (i == 30)
      CHECK(in_long.worst(1).error() == stability::error::too_few_samples);
  }
  CHECK(in_short.worst(0).has_value());
  REQUIRE(!in_short.worst(1));
  CHECK(in_short.worst(1).error() == stability::error::history_too_small);
  CHECK(in_long.worst(1).has_value());
  // Four and sixty fill the 64: the first trial would be the only one.
  stability::holdover<1> in_full(4, {60});
  stability::history<2> full(small);
  for (const auto ps : x) {
    full.push(ps);
    in_full.update(full);
  }
  REQUIRE(!in_full.worst(0));
  CHECK(in_full.worst(0).error() == stability::error::history_too_small);
  // Begun again, it answers as a new one does.
  long_one.clear();
  in_long.reset(long_one);
  CHECK_EQ(in_long.trials(0), 0u);
  for (std::size_t i = 200; i < 400; ++i) {
    long_one.push(x[i]);
    in_long.update(long_one);
    fresh.update(long_one);
  }
  CHECK_EQ(in_long.trials(1), fresh.trials(1));
  CHECK(in_long.worst(1)->to_double() == fresh.worst(1)->to_double());
  CHECK(in_long.mean(1)->to_double() == fresh.mean(1)->to_double());
}
