#include <array>
#include <cmath>
#include <limits>
#include <vtr/signal_envelope/envelope.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::signal_envelope;

TEST_CASE("envelope: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::invalid_parameter, error::overflow), "");
}

TEST_CASE("envelope: time constants and recurrence match independent long double steps") {
  for (double rate : {10000., 11111.25, 48000., 192000.})
    for (double tau : {.005, .02, .15}) {
      auto c = smoothing::prepare(rate, tau);
      REQUIRE(c);
      const long double a = std::exp(-1.L / (static_cast<long double>(rate) * tau));
      CHECK(std::abs(static_cast<long double>(c->step()) - (1 - a)) < 2e-16L);
      power_state s{};
      for (unsigned n = 1; n <= 200; ++n) {
        auto r = evaluate(*c, s, 1);
        REQUIRE(r);
        s = *r;
        CHECK(std::abs(static_cast<long double>(s.value) - (1 - std::pow(a, n))) < 2e-13L);
      }
    }
}
TEST_CASE("envelope: signed smoothing is convex at extreme finite values") {
  auto c = smoothing::prepare(48000, .02);
  REQUIRE(c);
  const auto max = std::numeric_limits<double>::max();
  CHECK(smooth(*c, max, max) == max);
  auto x = smooth(*c, -max, max);
  REQUIRE(x);
  CHECK(std::isfinite(*x) && *x >= -max && *x <= max);
  auto immediate = smoothing::prepare(1, 1e-10);
  REQUIRE(immediate);
  CHECK(smooth(*immediate, -5, 7) == 7);
}
TEST_CASE("envelope: invalid preparation power and state are explicit failures") {
  const auto nan = std::numeric_limits<double>::quiet_NaN(),
             inf = std::numeric_limits<double>::infinity();
  for (double x : {0., -1., nan, inf}) {
    CHECK(!smoothing::prepare(x, .1));
    CHECK(!smoothing::prepare(48000, x));
  }
  CHECK(!smoothing::prepare(192000, 1e308));
  auto tiny = smoothing::prepare(1, std::numeric_limits<double>::denorm_min());
  REQUIRE(tiny);
  CHECK(tiny->step() == 1); // Its sampled response is instantaneous.
  auto c = smoothing::prepare(48000, .1);
  REQUIRE(c);
  CHECK(!evaluate(*c, {}, -1));
  CHECK(!evaluate(*c, {}, nan));
  CHECK(!evaluate(*c, {inf}, 0));
  CHECK(!evaluate(*c, {-1}, 0));
  CHECK(!smooth(*c, nan, 0));
  CHECK(!smooth(*c, 0, inf));
}
