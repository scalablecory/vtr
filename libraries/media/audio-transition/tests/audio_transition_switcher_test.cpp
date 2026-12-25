// The switcher: filters by one call, wishes that wait, and both shapes of a fade.
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <span>
#include <utility>
#include <vector>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/testing/testing.hpp>

namespace change = vtr::audio_transition;
using coefficients = vtr::audio_process::section_coefficients;

namespace {
// A filter that only makes a sample `by` times as large: what comes out shows the fade.
coefficients times(double by) { return {.b0 = by}; }
constexpr change::playing quick{.fade_frames = 11, .unheard_frames = 5};

template <class Switcher>
std::vector<float> listen(Switcher& from, std::size_t frames, std::size_t channels = 1,
                          std::size_t piece = 1000) {
  std::vector<float> ones(frames * channels, 1.0f);
  for (std::span<float> left(ones); !left.empty();) {
    const auto block = left.first(std::min(left.size(), piece * channels));
    if (!from.process(block))
      return {};
    left = left.subspan(block.size());
  }
  return ones;
}
bool near(double one, double two) { return std::fabs(one - two) < 1e-6; }
} // namespace

TEST_CASE("switcher: the first filters are heard at once, and later ones are faded to") {
  change::switcher<1, 1> radio(quick);
  CHECK(radio.play({times(0.5)}));
  CHECK(!radio.changing());
  CHECK(listen(radio, 3) == std::vector<float>(3, 0.5f));
  CHECK(radio.play({times(1)}));
  CHECK(radio.changing());
  const auto heard = listen(radio, 20);
  REQUIRE(heard.size() == 20);
  for (std::size_t i = 0; i < 5; ++i)
    CHECK_EQ(heard[i], 0.5f);
  for (std::size_t i = 0; i <= 10; ++i)
    CHECK(near(heard[5 + i], 0.5 + 0.05 * static_cast<double>(i)));
  CHECK_EQ(heard[19], 1.0f);
  CHECK(!radio.changing());
}
TEST_CASE("switcher: a wish during a change waits, the last one wins, in blocks of any size") {
  std::vector<std::vector<float>> all;
  for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{100}}) {
    change::switcher<1, 2> radio(quick);
    CHECK(radio.play({times(0)}));
    CHECK(radio.play({times(1)}));
    auto heard = listen(radio, 7, 2, piece);
    CHECK(radio.play({times(0.3)}));
    CHECK(radio.play({times(0.5)}));
    std::ranges::copy(listen(radio, 60, 2, piece), std::back_inserter(heard));
    CHECK(!radio.changing());
    all.push_back(heard);
  }
  REQUIRE(all[0].size() == 134);
  CHECK(all[0] == all[1] && all[0] == all[2]);
  CHECK_EQ(all[0][2 * 15], 1.0f); // the end of the first fade; then 5 frames, and 11
  CHECK_EQ(all[0][2 * 20], 1.0f);
  CHECK(near(all[0][2 * 22], 0.95));
  CHECK(near(all[0][2 * 31 + 1], 0.5));
}
TEST_CASE("switcher: a wish that is on its way already, or is heard, is no second change") {
  change::switcher<1, 1> radio(quick);
  CHECK(radio.play({times(1)}));
  CHECK(radio.play({times(1)}));
  CHECK(!radio.changing());
  CHECK(radio.play({times(0)}));
  listen(radio, 3);
  CHECK(radio.play({times(1)}));
  CHECK(radio.play({times(0)})); // taken back
  CHECK_EQ(listen(radio, 100).back(), 0.0f);
}
TEST_CASE("switcher: with equal power the squares of both weights add up to one") {
  using change::shape;
  // A bank of silence and one of ones on the two sides of the fade: the old one's weight, and
  // the new one's.
  std::array<std::vector<float>, 2> heard;
  for (int side = 0; side < 2; ++side) {
    change::switcher<1, 1, shape::equal_power> radio(quick);
    CHECK(radio.play({times(side == 0 ? 1 : 0)}));
    CHECK(radio.play({times(side == 0 ? 0 : 1)}));
    heard[side] = listen(radio, 20);
    REQUIRE(heard[side].size() == 20);
  }
  for (std::size_t i = 0; i < 20; ++i) {
    const double old = heard[0][i], fresh = heard[1][i];
    CHECK(near(old * old + fresh * fresh, 1));
  }
  CHECK(near(heard[0][10], std::sqrt(0.5)));
  CHECK_EQ(heard[1][15], 1.0f);
}
TEST_CASE("switcher: strength and gain are those of both effects") {
  change::switcher<2, 1> radio(
      {.strength = 0.5, .gain = 2, .fade_frames = 11, .unheard_frames = 5});
  CHECK(radio.play({times(0.5), times(0)}));
  CHECK_EQ(listen(radio, 1)[0], 1.0f); // half of nothing and half of 1, twice as loud
  CHECK(radio.play({times(0.5), times(2)}));
  CHECK_EQ(listen(radio, 30).back(), 2.0f);
}
TEST_CASE("switcher: a filter runs unheard until it has settled, and no longer than 480000") {
  // One pole at `at` falls to 1/e in -1 / log(at) frames: 100 of them here.
  const auto frames_of = [](double at, change::playing how = {.fade_frames = 10}) {
    change::switcher<1, 1> radio(how);
    CHECK(radio.play({times(1)}));
    CHECK(radio.play({coefficients{.b0 = 1 - at, .a1 = -at}}));
    std::size_t count = 0;
    for (std::array<float, 1> frame{1}; radio.changing(); frame = {1}, ++count)
      if (count > 500000 || !radio.process(frame))
        return std::size_t{0};
    return count;
  };
  const auto quickly = frames_of(std::exp(-0.01));
  CHECK(quickly >= 700 + 9 && quickly <= 700 + 11);
  CHECK_EQ(frames_of(1 - 1e-9), change::most_unheard_frames + 10);
  // Unless the program says how long.
  CHECK_EQ(frames_of(std::exp(-0.01), {.fade_frames = 10, .unheard_frames = 5}), std::size_t{15});
}
TEST_CASE("switcher: what cannot be played is refused, and what fails says so until reset") {
  using change::error;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  change::switcher<1, 2> radio(quick);
  std::array<float, 4> block{1, 1, 1, 1};
  const auto early = radio.process(block);
  REQUIRE(!early);
  CHECK(early.error().code == error::unbound);
  CHECK(radio.play({times(1)}) == std::expected<void, error>(std::unexpected(error::unbound)));
  radio.reset();
  CHECK(radio.play({times(0.5)}));
  CHECK(radio.play({coefficients{.a2 = 1}}) ==
        std::expected<void, error>(std::unexpected(error::not_ready)));
  CHECK(radio.play({times(nan)}) == std::expected<void, error>(std::unexpected(error::not_ready)));
  CHECK(radio.process(block));
  CHECK_EQ(block[3], 0.5f);
  block[2] = std::numeric_limits<float>::quiet_NaN();
  CHECK(!radio.process(block));
  block[2] = 1;
  CHECK(!radio.process(block));
  radio.reset();
  CHECK(radio.process(block));
  CHECK(!radio.process(std::span(block).first(3)));

  change::switcher<1, 1> hard({.fade_frames = 1}), loud({.gain = -1});
  CHECK(hard.play({times(1)}) ==
        std::expected<void, error>(std::unexpected(error::invalid_parameter)));
  CHECK(loud.play({times(1)}) ==
        std::expected<void, error>(std::unexpected(error::invalid_parameter)));
}
