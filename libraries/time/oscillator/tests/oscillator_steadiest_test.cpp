#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <random>

#include <vtr/oscillator/steadiest.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using oscillator::steadiest;

namespace {
timebase::offset ahead(std::int64_t ps) { return timebase::ahead(timebase::ps(double(ps))); }

// Two oscillators whose rate jitters by so many picoseconds each second.
class two {
public:
  std::array<double, 2> jitter{20, 60};
  std::array<std::int64_t, 2> read() {
    for (std::size_t i = 0; i < 2; ++i) {
      double sum = -6;
      for (int k = 0; k < 12; ++k)
        sum += double(bits_() >> 11) * 0x1p-53;
      at_[i] += std::int64_t(jitter[i] * sum);
    }
    return at_;
  }

private:
  std::mt19937_64 bits_{4};
  std::array<std::int64_t, 2> at_{};
};

std::unique_ptr<steadiest<2>> over(double seconds) {
  return std::make_unique<steadiest<2>>(oscillator::steadiest_config{.over = timebase::s(seconds)});
}
} // namespace

TEST_CASE("it chooses as pps_statistics and selector do, and gives the same deviation") {
  using statistics = oscillator::pps_statistics<7, 1024>;
  const auto first = std::make_unique<statistics>(), second = std::make_unique<statistics>();
  const std::array<const statistics*, 2> both{first.get(), second.get()};
  oscillator::selector choice;
  const auto best = over(16);
  two clocks;
  int changes = 0;
  std::optional<std::size_t> before;
  for (int second_now = 0; second_now < 9000; ++second_now) {
    if (second_now == 3000)
      clocks.jitter = {400, 60};
    if (second_now == 6000)
      clocks.jitter = {40, 60};
    const auto off = clocks.read();
    first->push(off[0]);
    second->push(off[1]);
    const int want = choice.choose(both, 4);
    const auto got = best->add({ahead(off[0]), ahead(off[1])});
    CHECK_EQ(got ? int(*got) : -1, want);
    changes += got != before ? 1 : 0;
    before = got;
    if (got) {
      CHECK_EQ(best->deviation(0).value(), first->adev(4).value());
      CHECK_EQ(best->deviation(1).value(), second->adev(4).value());
    }
  }
  CHECK_EQ(changes, 3); // the first, the second when it fails, and the first again
}

TEST_CASE("nothing is chosen before twice the span and 30 seconds more") {
  const auto best = over(16);
  two clocks;
  for (int i = 0; i < 61; ++i) {
    const auto off = clocks.read();
    CHECK(!best->add({ahead(off[0]), ahead(off[1])}));
    CHECK(!best->deviation(0));
  }
  const auto off = clocks.read();
  CHECK(best->add({ahead(off[0]), ahead(off[1])}) == std::optional<std::size_t>(0));
}

TEST_CASE("one that is not read is not used until it has a record again") {
  const auto best = over(1);
  two clocks;
  std::optional<std::size_t> use;
  for (int i = 0; i < 100; ++i) {
    const auto off = clocks.read();
    use = best->add({ahead(off[0]), ahead(off[1])});
  }
  CHECK(use == std::optional<std::size_t>(0));
  const auto lose_the_first = [&](std::optional<timebase::offset> read) {
    CHECK(best->add({read, ahead(clocks.read()[1])}) == std::optional<std::size_t>(1));
    int seconds = 0;
    do {
      const auto off = clocks.read();
      use = best->add({ahead(off[0]), ahead(off[1])});
      ++seconds;
    } while (use != std::optional<std::size_t>(0) && seconds < 1000);
    CHECK_EQ(seconds, 32); // twice the span and 30
  };
  lose_the_first(std::nullopt);
  lose_the_first(timebase::ahead(timebase::s(std::numeric_limits<double>::quiet_NaN())));
  lose_the_first(timebase::ahead(timebase::s(5e6))); // 58 days
  CHECK(best->add({std::nullopt, std::nullopt}) == std::nullopt);
}

TEST_CASE("a rate that differs between the two is not unsteadiness") {
  const auto best = over(16);
  two clocks;
  std::optional<std::size_t> use;
  for (std::int64_t i = 0; i < 200; ++i) {
    const auto off = clocks.read();
    use = best->add({ahead(off[0] + i * 50'000'000), ahead(off[1])}); // 50 ppm fast
  }
  CHECK(use == std::optional<std::size_t>(0));
}

TEST_CASE("the span is whole seconds from 1 to 511") {
  const auto valid = [](double seconds, double margin) {
    return oscillator::steadiest_config{.over = timebase::s(seconds), .margin = margin}.valid();
  };
  const double no_number = std::numeric_limits<double>::quiet_NaN();
  CHECK(valid(1, 1.2));
  CHECK(valid(511, 1));
  for (const double wrong : {0.0, 0.5, 1.5, 512.0, -1.0, 1e30, no_number})
    CHECK(!valid(wrong, 1.2));
  for (const double wrong : {0.9, no_number, std::numeric_limits<double>::infinity()})
    CHECK(!valid(16, wrong));
  CHECK(testing::panics([] { over(512); }));
}

TEST_CASE("the longest span still has its whole window") {
  const auto best = over(511);
  two clocks;
  for (int i = 0; i < 4000; ++i) {
    const auto off = clocks.read();
    best->add({ahead(off[0]), ahead(off[1])});
  }
  const auto white = 20e-12 / std::sqrt(511.0); // what a rate that jitters by 20 ps/s has
  CHECK(best->deviation(0).value() > white / 3 && best->deviation(0).value() < white * 3);
}
