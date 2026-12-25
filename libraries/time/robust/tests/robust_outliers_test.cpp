// robust::outliers and robust::creep: readings in their own unit, holes and nonsense included.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <vector>

#include <vtr/robust/creep.hpp>
#include <vtr/robust/outliers.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::robust;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr double endless = std::numeric_limits<double>::infinity();

double middle_of(std::vector<double> all) {
  std::sort(all.begin(), all.end());
  const std::size_t half = all.size() / 2;
  return all.size() % 2 != 0 ? all[half] : (all[half - 1] + all[half]) / 2;
}

// The window's answers against the definition, for whole and half numbers with many ties.
template <std::size_t Window>
void compare_with_sorting(std::uint32_t seed) {
  std::mt19937 random(seed);
  outliers<Window> under_test({.sigmas = 3, .step = 0.5});
  std::vector<double> last;
  for (int i = 0; i < 2000; ++i) {
    const auto kind = random() % 20;
    const double reading = static_cast<double>(random() % 16) / 2 + (kind == 0 ? 1e6 : -4);
    bool odd = false;
    if (last.size() >= 3) {
      const double center = middle_of(last);
      std::vector<double> away;
      for (const double one : last)
        away.push_back(std::fabs(one - center));
      const double deviation = std::max(0.5, 1.4826 * middle_of(away));
      REQUIRE(under_test.median() == center);
      REQUIRE(under_test.deviation() == deviation);
      odd = std::fabs(reading - center) > 3 * deviation;
    }
    REQUIRE(under_test.add(reading) == odd);
    if (last.size() == Window)
      last.erase(last.begin());
    last.push_back(reading);
    REQUIRE(under_test.full() == (last.size() == Window));
  }
}
} // namespace

TEST_CASE("outliers: median, deviation and verdict equal their definitions") {
  compare_with_sorting<3>(1);
  compare_with_sorting<4>(2);
  compare_with_sorting<7>(3);
  compare_with_sorting<16>(4);
  compare_with_sorting<31>(5);
}

TEST_CASE("outliers: a deviation is one step at least, and the limit itself is believed") {
  outliers<5> odd({.sigmas = 10, .step = 0.25});
  for (int i = 0; i < 5; ++i)
    CHECK(!odd.add(20));
  CHECK_EQ(odd.deviation(), 0.25);
  CHECK(!odd.add(22.5));
  CHECK(odd.add(22.75));
}

TEST_CASE("outliers: what is no number is thrown out, counted, and not kept") {
  outliers<5> odd({.sigmas = 10, .step = 1});
  CHECK(odd.add(no_number)); // as the first one too
  for (const double reading : {4.0, 5.0, 6.0})
    CHECK(!odd.add(reading));
  for (int i = 0; i < 10; ++i) {
    CHECK(odd.add(no_number));
    CHECK(odd.add(endless));
    CHECK(odd.add(-endless));
  }
  CHECK_EQ(odd.not_numbers(), 31u);
  CHECK(!odd.full());
  CHECK_EQ(odd.median(), 5.0);
  CHECK(!odd.add(5));
  CHECK(odd.add(1000));
}

TEST_CASE("outliers: a level that moved is believed after half a window") {
  outliers<31> odd({.sigmas = 10, .step = 0.01});
  for (int i = 0; i < 40; ++i)
    CHECK(!odd.add(-18 + 0.01 * (i % 9)));
  int refused = 0;
  for (int i = 0; i < 100; ++i)
    refused += odd.add(-22 + 0.01 * (i % 9));
  CHECK_EQ(refused, 16);
  odd.clear();
  CHECK(!odd.full());
  CHECK(!odd.add(50));
}

TEST_CASE("outliers and creep: a configuration that means nothing is not valid") {
  CHECK((outlier_config{.sigmas = 3, .step = 1}.valid()));
  CHECK(!(outlier_config{.sigmas = 0, .step = 1}.valid()));
  CHECK(!(outlier_config{.sigmas = 3, .step = 0}.valid()));
  CHECK(!(outlier_config{.sigmas = endless, .step = 1}.valid()));
  CHECK(!(outlier_config{.sigmas = 3, .step = no_number}.valid()));
  CHECK((creep_config{.usual = 0, .spread = 1}.valid()));
  CHECK(!(creep_config{.usual = 1, .spread = 0}.valid()));
  CHECK(!(creep_config{.usual = no_number, .spread = 1}.valid()));
  CHECK(!(creep_config{.usual = 0, .spread = 1, .ignore = -1}.valid()));
  CHECK(!(creep_config{.usual = 0, .spread = 1, .call = 0}.valid()));
}

TEST_CASE("creep: tells by how much and since when, in the unit of the readings") {
  for (const double by : {24.0, -24.0}) {
    creep watch({.usual = 140, .spread = 12});
    for (int i = 0; i < 100; ++i)
      REQUIRE(!watch.add(140 + (i % 2 != 0 ? 3 : -3)));
    // Two spreads higher, half a spread of each is forgotten: the sixth passes 8.
    int taken = 0;
    std::optional<change> found;
    while (!found && taken < 20) {
      found = watch.add(140 + by);
      ++taken;
    }
    REQUIRE(found.has_value());
    CHECK_EQ(taken, 6);
    CHECK_EQ(found->by, by);
    CHECK_EQ(found->readings_ago, 6u);
    // It begins again, and finds what stays again.
    for (int i = 0; i < 5; ++i)
      CHECK(!watch.add(140 + by));
    CHECK(watch.add(140 + by).has_value());
  }
}

TEST_CASE("creep: a hole does not end the watch, nor make the change smaller") {
  creep watch({.usual = 0, .spread = 1});
  for (int i = 0; i < 5; ++i) {
    CHECK(!watch.add(2));
    CHECK(!watch.add(no_number));
    CHECK(!watch.add(endless));
  }
  CHECK_EQ(watch.not_numbers(), 10u);
  const auto found = watch.add(2);
  REQUIRE(found.has_value());
  CHECK_EQ(found->by, 2.0);
  CHECK_EQ(found->readings_ago, 6u);
}
