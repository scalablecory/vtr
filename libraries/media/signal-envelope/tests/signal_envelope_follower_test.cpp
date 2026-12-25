// The needle: its times, its hold, blocks of channels, and samples that are no numbers.
#include <array>
#include <cmath>
#include <limits>
#include <type_traits>
#include <vector>
#include <vtr/signal_envelope/follower.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::signal_envelope;

namespace {
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();

// Whether a needle of these settings is refused, and why.
bool refuses(double rate, times how, error why) {
  const auto make = +[](double r, times t) { (void)follower(r, t); };
  auto volatile call = make;
  try {
    call(rate, how);
  } catch (const vtr::invalid_argument& thrown) {
    return thrown.is(why);
  }
  return false;
}
} // namespace

TEST_CASE("follower: goes 63 % of the way up in its rise, and down in its fall") {
  for (const double rate : {8000., 44100., 192000.}) {
    follower needle(rate, {.rise_seconds = 0.02, .fall_seconds = 0.3});
    for (int i = 0; i < static_cast<int>(rate * 0.02); ++i)
      needle.follow(i % 2 ? 0.5 : -0.5); // the size counts, not the sign
    CHECK(std::fabs(needle.level() - 0.5 * (1 - std::exp(-1.0))) < 1e-9);
    for (int i = 0; i < static_cast<int>(rate); ++i)
      needle.follow(0.5);
    CHECK(std::fabs(needle.level() - 0.5) < 1e-9);
    for (int i = 0; i < static_cast<int>(rate * 0.3); ++i)
      needle.follow(0);
    CHECK(std::fabs(needle.level() - 0.5 * std::exp(-1.0)) < 1e-9);
  }
}
TEST_CASE("follower: a time of 0 is at once") {
  follower needle(48000, {.rise_seconds = 0, .fall_seconds = 0});
  CHECK(needle.follow(-0.7) == 0.7 && std::fabs(needle.follow(0.1) - 0.1) < 1e-15);
  CHECK(needle.follow(0) == 0);
}
TEST_CASE("follower: a peak stays for the hold, and each new one begins it again") {
  follower needle(1000, {.rise_seconds = 0, .fall_seconds = 0, .hold_seconds = 0.01});
  needle.follow(0.8);
  for (int i = 0; i < 10; ++i)
    REQUIRE(needle.follow(0.1) == 0.8);
  CHECK(std::fabs(needle.follow(0.1) - 0.1) < 1e-15);
  needle.reset();
  needle.follow(0.8);
  for (int i = 0; i < 5; ++i)
    needle.follow(0);
  needle.follow(0.8);
  for (int i = 0; i < 10; ++i)
    REQUIRE(needle.follow(0) == 0.8);
  CHECK(needle.follow(0) == 0);
}
TEST_CASE("follower: in a block the loudest channel of each frame counts") {
  const times how{.rise_seconds = 0.001, .fall_seconds = 0.01};
  std::vector<float> block(3 * 500);
  for (std::size_t i = 0; i < block.size(); ++i)
    block[i] = static_cast<float>(std::sin(0.7 * double(i)) / double(1 + i % 3));
  follower whole(48000, how), single(48000, how);
  whole.follow(block, 3);
  for (std::size_t i = 0; i < block.size(); i += 3)
    single.follow(
        std::max({std::fabs(block[i]), std::fabs(block[i + 1]), std::fabs(block[i + 2])}));
  CHECK(whole.level() == single.level() && whole.level() > 0.1);
  whole.follow({}, 3); // an empty block is no sound, and not silence
  CHECK(whole.level() == single.level());
}
TEST_CASE("follower: a block that ends inside a frame is the program's mistake") {
  CHECK(vtr::testing::panics([] {
    const std::array<float, 3> block{};
    follower(48000, {}).follow(block, 2);
  }));
  CHECK(vtr::testing::panics([] { follower(48000, {}).follow(std::array<float, 1>{}, 0); }));
}
TEST_CASE("follower: a sample that is no number is silence, and counted") {
  follower needle(48000, {.rise_seconds = 0, .fall_seconds = 0});
  needle.follow(0.5);
  CHECK(needle.follow(not_a_number) == 0 && needle.follow(inf) == 0 && needle.replaced() == 2);
  const std::array<float, 4> block{0.25F, float(not_a_number), float(-inf), 0.5F};
  needle.follow(block, 2);
  CHECK(needle.level() == 0.5 && needle.replaced() == 4);
  needle.reset();
  CHECK(needle.level() == 0 && needle.replaced() == 4);
}
TEST_CASE("follower: the level in decibels has a floor") {
  follower needle(48000, {.rise_seconds = 0, .fall_seconds = 0});
  CHECK(needle.level_db() == -120 && needle.level_db(-60) == -60);
  needle.follow(1);
  CHECK(needle.level_db() == 0);
  needle.follow(0.1);
  CHECK(std::fabs(needle.level_db() + 20) < 1e-12);
  needle.follow(1e-5);
  CHECK(needle.level_db(-60) == -60 && std::fabs(needle.level_db() + 100) < 1e-9);
}
TEST_CASE("follower: comes to exact silence, by no way through tiny numbers") {
  follower needle(48000, {.rise_seconds = 0, .fall_seconds = 0.001});
  needle.follow(1);
  bool tiny = false;
  for (int i = 0; i < 48000; ++i) {
    needle.follow(0);
    tiny = tiny || (needle.level() != 0 && needle.level() < 1e-200);
  }
  CHECK(needle.level() == 0 && !tiny);
}
TEST_CASE("follower: impossible settings are refused, with what is wrong") {
  for (const double rate : {0., -1., not_a_number, inf})
    CHECK(refuses(rate, {}, error::invalid_parameter));
  CHECK(refuses(0, {.rise_seconds = 0, .fall_seconds = 0}, error::invalid_parameter));
  for (const double bad : {-0.1, not_a_number, inf}) {
    CHECK(refuses(48000, {.rise_seconds = bad}, error::invalid_parameter));
    CHECK(refuses(48000, {.fall_seconds = bad}, error::invalid_parameter));
    CHECK(refuses(48000, {.hold_seconds = bad}, error::invalid_parameter));
  }
  CHECK(refuses(48000, {.fall_seconds = 1e300}, error::unrepresentable));
}
TEST_CASE("follower: no call can throw, and nothing owns memory") {
  follower needle(48000, {});
  CHECK(noexcept(needle.follow(1)) && noexcept(needle.follow({}, 1)));
  CHECK(noexcept(needle.level_db()) && noexcept(needle.reset()));
  CHECK(std::is_trivially_copyable_v<follower>);
}
