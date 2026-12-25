// The gain that is down in time: never above what a frame may have, a straight line down, a
// hold, and the way back.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>
#include <vtr/signal_envelope/ahead.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::signal_envelope;

namespace {
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();

// The gains for all of `most`, each beside the frame that it is for.
std::vector<double> gains(ahead<>& gain, std::vector<double> most) {
  const std::size_t frames = most.size();
  most.resize(frames + gain.frames(), 1);
  std::vector<double> made;
  for (const double one : most)
    made.push_back(gain.follow(one));
  return {made.begin() + static_cast<std::ptrdiff_t>(gain.frames()), made.end()};
}
} // namespace

TEST_CASE("ahead: no frame ever gets more than it may have") {
  std::uint32_t bits = 1;
  for (const double rate : {8000., 44100., 192000.})
    for (const ahead_times how :
         {ahead_times{}, {0.0015, 0, 0}, {0, 0.01, 0.1}, {0.001, 0.002, 1}}) {
      std::vector<double> most(20000, 1);
      for (double& one : most) {
        bits = bits * 1664525 + 1013904223;
        if (bits % 97 == 0) // seldom enough that the gain comes back between two of them
          one = static_cast<double>(bits >> 8) / 0x1.1p24; // no whole number of the ring's steps
      }
      ahead<> gain(rate, how);
      const auto made = gains(gain, most);
      double over = 0, least = 1;
      for (std::size_t i = 0; i < most.size(); ++i) {
        over = std::max(over, made[i] - most[i]);
        least = std::min(least, made[i]);
      }
      CHECK(over <= 0);
      CHECK(least >= 0);
    }
}
TEST_CASE("ahead: goes down in a straight line, holds, and comes back by 63 % in its time") {
  constexpr std::size_t loud = 5000;
  std::vector<double> most(30000, 1);
  most[loud] = 0.5;
  ahead<> gain(48000, {.ahead_seconds = 0.0015, .hold_seconds = 0.01, .release_seconds = 0.1});
  CHECK_EQ(gain.frames(), std::size_t{72});
  const auto made = gains(gain, most);
  CHECK_EQ(made[loud - 73], 1.0);
  double bend = 0; // the largest distance from the line
  for (std::size_t i = 0; i <= 72; ++i)
    bend = std::max(bend, std::fabs(made[loud - 72 + i] - (1 - 0.5 * double(i + 1) / 73)));
  CHECK(bend < 1e-8);
  // At least the hold, and at most a third more of it and of the way down.
  const auto back = static_cast<std::size_t>(
      std::ranges::find_if(made.begin() + loud, made.end(), [](double one) { return one > 0.5; }) -
      made.begin());
  CHECK(back >= loud + 480);
  CHECK(back <= loud + (480 + 73) * 4 / 3 + 4);
  // The mean over 73 frames comes 36 later than what it is made of.
  CHECK(std::fabs(made[back + 4800 + 36] - (1 - 0.5 * std::exp(-1.0))) < 0.001);
}
TEST_CASE("ahead: is exactly 1 again, and exactly the same after a million frames") {
  ahead<> gain(48000, {}), late(48000, {});
  std::uint32_t bits = 7;
  for (int i = 0; i < 1000000; ++i) {
    bits = bits * 1664525 + 1013904223;
    (void)late.follow(static_cast<double>(bits >> 8) / 0x1p24);
  }
  double last = 0;
  for (int i = 0; i < 200000; ++i)
    last = late.follow(1);
  CHECK_EQ(last, 1.0);
  for (int i = 0; i < 1200000; ++i) // so that both have counted as far
    (void)gain.follow(1);
  bool same = true;
  for (int i = 0; i < 3000; ++i) {
    const double most = i % 700 == 0 ? 0.25 : 1;
    same = same && gain.follow(most) == late.follow(most);
  }
  CHECK(same);
}
TEST_CASE("ahead: what is no gain is 1, and below 0 is silence") {
  ahead<> gain(1000, {.ahead_seconds = 0, .hold_seconds = 0, .release_seconds = 0});
  CHECK_EQ(gain.frames(), std::size_t{0});
  CHECK_EQ(gain.follow(not_a_number), 1.0);
  CHECK_EQ(gain.follow(7), 1.0);
  CHECK_EQ(gain.follow(-1), 0.0);
  ahead<> none;
  CHECK_EQ(none.follow(0.25), 0.25);
  CHECK_EQ(none.frames(), std::size_t{0});
}
TEST_CASE("ahead: a new release counts from the next frame, and one that cannot be is ignored") {
  ahead<> gain(1000, {.ahead_seconds = 0, .hold_seconds = 0, .release_seconds = 10});
  gain.set_release(1000, 0);
  gain.set_release(1000, -1);
  gain.set_release(1000, not_a_number);
  gain.set_release(1000, 1e300);
  double back = 0;
  (void)gain.follow(0);
  for (int i = 0; i < 4; ++i)
    back = gain.follow(1);
  CHECK_EQ(back, 1.0);
}
TEST_CASE("ahead: impossible settings are refused, by a value and by the constructor") {
  const auto refuses = [](double rate, ahead_times how, error why) {
    auto (*volatile make)(double, ahead_times)->void = [](double r, ahead_times t) {
      (void)ahead<100>(r, t);
    };
    try {
      make(rate, how);
    } catch (const vtr::invalid_argument& no) {
      return no.is(why) && ahead<100>::refused(rate, how) == std::optional(why);
    }
    return false;
  };
  CHECK(!ahead<100>::refused(1000, {.ahead_seconds = 0.1}));
  CHECK(refuses(1000, {.ahead_seconds = 0.1006}, error::invalid_parameter));
  CHECK(refuses(0, {}, error::invalid_parameter));
  CHECK(refuses(not_a_number, {}, error::invalid_parameter));
  CHECK(refuses(std::numeric_limits<double>::infinity(), {}, error::invalid_parameter));
  CHECK(refuses(1000, {.ahead_seconds = -1}, error::invalid_parameter));
  CHECK(refuses(1000, {.hold_seconds = -1}, error::invalid_parameter));
  CHECK(refuses(1000, {.release_seconds = not_a_number}, error::invalid_parameter));
  CHECK(refuses(1000, {.hold_seconds = 1e30}, error::unrepresentable));
  CHECK(refuses(1000, {.release_seconds = 1e30}, error::unrepresentable));
}
TEST_CASE("ahead: every call but the constructor is noexcept") {
  CHECK(noexcept(std::declval<ahead<>&>().follow(1)));
  CHECK(noexcept(std::declval<ahead<>&>().set_release(1, 1)));
  CHECK(noexcept(ahead<>::refused(1, {})));
}
