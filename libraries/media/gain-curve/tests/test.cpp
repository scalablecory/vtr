#include <algorithm>
#include <cmath>
#include <limits>
#include <vtr/gain_curve/compression.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::gain_curve;

TEST_CASE("gain curve: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::invalid_parameter, error::unrepresentable), "");
}

TEST_CASE("gain-curve: hard and soft knees match independent long double transfer") {
  for (double ratio : {1., 2., 10., 1000.})
    for (double knee : {0., .001, 6., 24.})
      for (double range : {0., 3., 120.})
        for (int i = -240; i <= 200; ++i) {
          const double level = i * .25;
          compression c{-24, ratio, knee, range};
          auto r = reduction(c, level);
          REQUIRE(r);
          const auto p = prepared_compression::prepare(c);
          REQUIRE(p);
          CHECK(p->reduction(level) == r);
          CHECK(p->settings().threshold_db == c.threshold_db);
          const long double d = static_cast<long double>(level) + 24,
                            h = static_cast<long double>(knee) / 2;
          long double expected = 0;
          if (d > -h && ratio != 1) {
            if (knee == 0 || d >= h)
              expected = (1 - 1 / static_cast<long double>(ratio)) * d;
            else
              expected = (1 - 1 / static_cast<long double>(ratio)) * (d + h) * (d + h) / (2 * knee);
          }
          expected = std::clamp(expected, 0.L, static_cast<long double>(range));
          CHECK(std::abs(static_cast<long double>(*r) - expected) < 2e-13L);
        }
}
TEST_CASE("gain-curve: attenuation conversion preserves unity and bounded limits") {
  for (double db : {0., -6., -120., -1000.}) {
    auto r = linear(db);
    REQUIRE(r);
    const auto ref = std::exp(static_cast<long double>(db) * std::log(10.L) / 20);
    CHECK(std::abs(static_cast<long double>(*r) - ref) < 2e-14L * ref);
    CHECK(*r >= 0 && *r <= 1);
  }
  CHECK(linear(0) == 1);
  CHECK(linear(-std::numeric_limits<double>::max()) == 0);
}
TEST_CASE("gain-curve: invalid controls special inputs and unrepresentable differences fail") {
  const auto nan = std::numeric_limits<double>::quiet_NaN(),
             inf = std::numeric_limits<double>::infinity();
  for (unsigned i = 0; i < 4; ++i)
    for (double bad : {nan, inf}) {
      compression c;
      if (i == 0)
        c.threshold_db = bad;
      if (i == 1)
        c.ratio = bad;
      if (i == 2)
        c.knee_db = bad;
      if (i == 3)
        c.range_db = bad;
      CHECK(!reduction(c, 0));
    }
  CHECK(!reduction({0, .5, 0, 6}, 0));
  CHECK(!reduction({0, 2, -1, 6}, 0));
  CHECK(!reduction({0, 2, 0, -1}, 0));
  CHECK(!reduction({}, nan));
  CHECK(!linear(inf));
  CHECK(!linear(1));
  CHECK(!reduction({-std::numeric_limits<double>::max(), 2, 0, 6},
                   std::numeric_limits<double>::max()));
}
