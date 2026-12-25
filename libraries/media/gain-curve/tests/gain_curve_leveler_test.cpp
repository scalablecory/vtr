// The curve with a make-up gain.
#include <cmath>
#include <limits>
#include <type_traits>
#include <vtr/gain_curve/leveler.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::gain_curve;

namespace {
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr leveling voice{
    .threshold_db = -40, .ratio = 3, .knee_db = 10, .range_db = 40, .makeup_db = 18};
} // namespace

TEST_CASE("leveler: the make-up gain less what the curve takes off, and its factor") {
  const auto made = leveler::prepare(voice);
  REQUIRE(made);
  for (int i = -480; i <= 80; ++i) {
    const double level = i * 0.25;
    const auto cut =
        reduction({.threshold_db = -40, .ratio = 3, .knee_db = 10, .range_db = 40}, level);
    REQUIRE(cut);
    CHECK(std::fabs(made->gain_db(level) - (18 - *cut)) < 1e-12);
    const auto exact = std::pow(10.L, static_cast<long double>(made->gain_db(level)) / 20);
    CHECK(std::fabs(made->gain(level) - static_cast<double>(exact)) < 1e-14 * 10);
  }
  CHECK(made->gain_db(-100) == 18);
}
TEST_CASE("leveler: any level is right") {
  const auto made = leveler::prepare(voice);
  REQUIRE(made);
  CHECK(made->gain_db(-inf) == 18); // silence
  CHECK(made->gain_db(not_a_number) == 18);
  CHECK(made->gain_db(inf) == 18 - 40); // the whole range, and no more
  CHECK(made->gain(inf) > 0 && std::isfinite(made->gain(-inf)));
}
TEST_CASE("leveler: the defaults leave a quiet sound as it is, exactly") {
  const auto made = leveler::prepare({});
  REQUIRE(made);
  CHECK(made->gain(-60) == 1 && made->gain(-inf) == 1 && made->gain(0) < 1);
  // Twelve decibels over the threshold become four, however far that has to come down.
  const auto wall = leveler::prepare({.threshold_db = -60, .ratio = 1000, .knee_db = 0});
  REQUIRE(wall);
  CHECK(std::fabs(wall->gain_db(0) + 60 * 0.999) < 1e-12);
}
TEST_CASE("leveler: impossible settings are refused") {
  CHECK(leveler::prepare({.ratio = 0.5}) == std::unexpected(error::invalid_parameter));
  CHECK(!leveler::prepare({.threshold_db = not_a_number}) && !leveler::prepare({.knee_db = -1}));
  CHECK(!leveler::prepare({.range_db = -1}));
  for (const double bad : {120.5, -120.5, not_a_number, inf})
    CHECK(leveler::prepare({.makeup_db = bad}) == std::unexpected(error::invalid_parameter));
  CHECK(leveler::prepare({.makeup_db = 120}) && leveler::prepare({.makeup_db = -120}));
}
TEST_CASE("leveler: no call can throw, and nothing owns memory") {
  const auto made = leveler::prepare(voice);
  REQUIRE(made);
  CHECK(noexcept(made->gain(0)) && noexcept(leveler::prepare(voice)));
  CHECK(std::is_trivially_copyable_v<leveler>);
}
