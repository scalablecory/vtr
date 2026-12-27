// The units (units.hpp) and a moment as text (text.hpp): directions and scales, what does
// not convert, and texts against the C library's calendar.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <type_traits>

#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/text.hpp>
#include <vtr/timebase/units.hpp>

using namespace vtr::timebase;

TEST_CASE("timebase units: a time is read in the unit that it was made in") {
  CHECK_EQ(ns(2.1).ns(), 2.1);
  CHECK_EQ(us(5).us(), 5.0);
  CHECK_EQ(ms(40).ms(), 40.0);
  CHECK_EQ(s(60).seconds(), 60.0);
  CHECK(std::fabs(ps(40).ps() - 40.0) < 1e-13);
  CHECK_EQ(ms(1).us(), 1000.0);
  CHECK(std::fabs(ns(1500).us() - 1.5) < 1e-15);
  CHECK(fine_duration(vtr::time::seconds(60)) == s(60));
  CHECK(fine_duration(vtr::time::milliseconds(-5)) == ms(-5));
  CHECK(fine_duration(vtr::time::nanoseconds(3)) == ns(3));
  CHECK(s(1) + ms(500) == s(1.5));
  CHECK(s(1) - ms(500) == ms(500));
  CHECK(2 * s(3) == s(3) * 2);
  CHECK(s(3) / 2 == s(1.5));
  CHECK_EQ(s(3600) / s(60), 60.0);
  CHECK(ns(2) < us(1));
  CHECK(fine_duration{} == s(0));
}

TEST_CASE("timebase units: an offset says its direction, and is negative against it") {
  const offset fore = ahead(ms(40)), aft = behind(ms(40));
  CHECK_EQ(fore.ahead().ms(), 40.0);
  CHECK_EQ(fore.behind().ms(), -40.0);
  CHECK_EQ(aft.behind().ms(), 40.0);
  CHECK_EQ(aft.ahead().ms(), -40.0);
  CHECK_EQ(aft.size().ms(), 40.0);
  CHECK_EQ(fore.size().ms(), 40.0);
  CHECK(fore == behind(ms(-40)));
  CHECK(fore + aft == offset{});
  CHECK(fore - aft == ahead(ms(80)));
}

TEST_CASE("timebase units: a clock that runs fast gains, and one that runs slow loses") {
  CHECK_EQ(fast(per_million(5)).fast().per_million(), 5.0);
  CHECK_EQ(fast(per_million(5)).slow().per_million(), -5.0);
  CHECK_EQ(slow(per_billion(20)).slow().per_billion(), 20.0);
  CHECK_EQ(slow(per_billion(20)).fast().per_billion(), -20.0);
  CHECK_EQ(slow(per_million(3)).size().fraction(), 3e-6);
  CHECK(per_billion(1000) == per_million(1));
  // 5 ppm of a day: 0.432 s.
  CHECK(std::fabs(fast(per_million(5)).gained_in(s(86400)).ahead().seconds() - 0.432) < 1e-15);
  CHECK(std::fabs(slow(per_million(5)).gained_in(s(86400)).behind().seconds() - 0.432) < 1e-15);
  CHECK(std::fabs(per_million(5).of(s(86400)).seconds() - 0.432) < 1e-15);
  CHECK(fast(per_million(5)) + slow(per_million(5)) == rate{});
  CHECK(fast(per_million(5)) - slow(per_million(5)) == fast(per_million(10)));
}

TEST_CASE("timebase units: none turns into a number or into another by itself") {
  CHECK(!(std::is_convertible_v<offset, double>));
  CHECK(!(std::is_convertible_v<double, offset>));
  CHECK(!(std::is_convertible_v<fine_duration, offset>));
  CHECK(!(std::is_convertible_v<offset, fine_duration>));
  CHECK(!(std::is_constructible_v<offset, fine_duration>));
  CHECK(!(std::is_convertible_v<double, fine_duration>));
  CHECK(!(std::is_convertible_v<fine_duration, double>));
  CHECK(!(std::is_convertible_v<double, parts>));
  CHECK(!(std::is_convertible_v<parts, rate>));
  CHECK(!(std::is_constructible_v<rate, parts>));
  CHECK((std::is_convertible_v<vtr::time::duration, fine_duration>));
  CHECK_EQ(sizeof(fine_duration), 8u);
  CHECK_EQ(sizeof(offset), 8u);
  CHECK_EQ(sizeof(parts), 8u);
  CHECK_EQ(sizeof(rate), 8u);
}

TEST_CASE("timebase units: a required value has no default, and takes what its type takes") {
  using told = required<fine_duration>;
  CHECK(!(std::is_default_constructible_v<told>));
  CHECK((std::is_convertible_v<vtr::time::duration, told>));
  CHECK(!(std::is_convertible_v<double, told>));
  const told from_library = vtr::time::seconds(60);
  CHECK(*from_library == s(60));
  CHECK(fine_duration(told(us(5))) == us(5));
}

TEST_CASE("timebase units: a NaN and an infinity are not finite") {
  CHECK(s(1).finite());
  CHECK(!s(std::nan("")).finite());
  CHECK(!ahead(s(HUGE_VAL)).finite());
  CHECK(!behind(s(HUGE_VAL)).finite());
  CHECK(!per_million(std::nan("")).finite());
  CHECK(!fast(per_million(HUGE_VAL)).finite());
  CHECK(ahead(s(1e300)).finite());
}

namespace {
constexpr utc_time at(std::int64_t year, unsigned month, unsigned day, int second_of_day = 0,
                      std::uint64_t fraction = 0, bool leap = false) {
  return {days_from_civil(year, month, day) * 86400 + second_of_day, fraction, leap};
}
std::string text(const utc_time& t, const text_format& how = {}) { return format(t, how).c_str(); }
} // namespace

TEST_CASE("timebase text: an offset says how much, and which way") {
  CHECK_EQ(format(behind(s(1.25))).view(), "1.250 s behind");
  CHECK_EQ(format(ahead(ms(40))).view(), "40.000 ms ahead");
  CHECK_EQ(format(ahead(ms(-40))).view(), "40.000 ms behind");
  CHECK_EQ(format(ahead(s(86400))).view(), "24 h ahead");
  // 0.0043 s has no exact double; the nearest is below it, and must not show 4.299.
  CHECK_EQ(format(behind(s(0.0043))).view(), "4.300 ms behind");
  // Rounded to what is shown, over the border between two units too.
  CHECK_EQ(format(behind(s(86399.9998))).view(), "24 h behind");
  CHECK_EQ(format(behind(s(7170))).view(), "2 h behind");
  CHECK_EQ(format(behind(s(3599.6))).view(), "1 h behind");
  CHECK_EQ(format(behind(s(90.4))).view(), "1 min 30 s behind");
  CHECK_EQ(format(behind(s(59.9996))).view(), "1 min behind");
  CHECK_EQ(format(behind(s(1.2346))).view(), "1.235 s behind");
  CHECK_EQ(format(behind(us(1234.6))).view(), "1.235 ms behind");
  CHECK_EQ(format(behind(ns(1234))).view(), "1.234 us behind");
  CHECK_EQ(format(offset{}).view(), "0 ns");
  CHECK_EQ(format(behind(ps(400))).view(), "0 ns");
  CHECK_EQ(format(behind(ps(600))).view(), "1 ns behind");
  const offset_text far = format(behind(s(1e300)));
  CHECK_EQ(far.view(), "2555555 h 33 min behind");
  CHECK_EQ(std::string_view(far.c_str()), far.view());
  CHECK(vtr::testing::panics([] { static_cast<void>(format(ahead(s(HUGE_VAL)))); }));
  CHECK(vtr::testing::panics([] { static_cast<void>(format(ahead(s(std::nan(""))))); }));
}

TEST_CASE("timebase text: a moment is a date and a time of day, east and west of UTC") {
  const utc_time t = at(2026, 12, 24, 18 * 3600 + 3 * 60 + 2);
  CHECK_EQ(text(t), "2026-12-24 18:03:02");
  CHECK_EQ(text(t, {.minutes_east = 60}), "2026-12-24 19:03:02+01:00");
  CHECK_EQ(text(t, {.minutes_east = 360}), "2026-12-25 00:03:02+06:00");
  CHECK_EQ(text(at(2026, 12, 24, 23 * 3600), {.minutes_east = 60}), "2026-12-25 00:00:00+01:00");
  CHECK_EQ(text(t, {.minutes_east = -1110}), "2026-12-23 23:33:02-18:30");
  CHECK_EQ(text(at(2026, 1, 1, 60), {.minutes_east = -2}), "2025-12-31 23:59:00-00:02");
  CHECK_EQ(civil(t, 60), (civil_time{2026, 12, 24, 19, 3, 2}));
  CHECK_EQ(text({-1, 0, false}), "1969-12-31 23:59:59");
  CHECK_EQ(text(at(-44, 3, 15)), "-0044-03-15 00:00:00");
  CHECK_EQ(text(at(12026, 1, 1)), "12026-01-01 00:00:00");
}

TEST_CASE("timebase text: the inserted second is 23:59:60, and 60 in every zone") {
  const auto leaps = leap_table::builtin();
  const std::int64_t change = days_from_civil(2017, 1, 1) * 86400;
  const auto utc = leaps.to_utc(instant::from_seconds(change + 36));
  REQUIRE(utc.has_value());
  CHECK_EQ(text(*utc), "2016-12-31 23:59:60");
  CHECK_EQ(text(*utc, {.digits = 1, .minutes_east = 60}), "2017-01-01 00:59:60.0+01:00");
  CHECK_EQ(format_tai(instant::from_seconds(change + 36)).view(), "2017-01-01 00:00:36");
}

TEST_CASE("timebase text: digits of a second are cut off, never rounded up") {
  const std::uint64_t almost = ~std::uint64_t{0}; // 1 - 2^-64
  CHECK_EQ(text(at(2026, 1, 1, 0, almost), {.digits = 3}), "2026-01-01 00:00:00.999");
  CHECK_EQ(text(at(2026, 1, 1, 0, almost), {.digits = 18}),
           "2026-01-01 00:00:00.999999999999999999");
  CHECK_EQ(text(at(2026, 1, 1, 0, std::uint64_t{1} << 63), {.digits = 2}),
           "2026-01-01 00:00:00.50");
  // A count of milliseconds shows as that count, though most have no exact fraction.
  for (int count = 0; count < 1000; ++count) {
    const auto then = instant::from_seconds(0) + duration::nanoseconds(count * 1'000'000);
    char expected[32];
    std::snprintf(expected, sizeof expected, "1970-01-01 00:00:00.%03d", count);
    REQUIRE(format_tai(then, {.digits = 3}).view() == expected);
  }
  // 2^-10 s is 0.0009765625 exactly.
  CHECK_EQ(text(at(2026, 1, 1, 0, std::uint64_t{1} << 54), {.digits = 10}),
           "2026-01-01 00:00:00.0009765625");
}

TEST_CASE("timebase text: the longest text fits, and its view ends where it does") {
  const utc_time last{INT64_MAX, ~std::uint64_t{0}, false}, first{INT64_MIN, 1, false};
  const text_format how{.digits = 18, .minutes_east = -1439};
  CHECK_EQ(text(last, how), "292277026596-12-03 15:31:07.999999999999999999-23:59");
  CHECK_EQ(text(first, how), "-292277022657-01-26 08:30:52.000000000000000000-23:59");
  const auto t = format(first, how);
  CHECK_EQ(t.view(), std::string_view(t.c_str()));
}

TEST_CASE("timebase text: 20,000 moments read as the C library writes them") {
  std::uint64_t x = 1;
  for (int i = 0; i < 20000; ++i) {
    x = x * 6364136223846793005u + 1442695040888963407u;
    const std::int64_t posix = static_cast<std::int64_t>(x >> 20) % 100'000'000'000;
    const int east = static_cast<int>(x % 2879) - 1439;
    const std::time_t shown = static_cast<std::time_t>(posix + east * 60);
    if (shown < 0)
      continue; // some C libraries know no moment before 1970
    std::tm tm{};
#ifdef _WIN32
    if (shown > 32'535'215'999)
      continue; // Windows' knows none after the year 3000, and ends the program when asked
    REQUIRE(gmtime_s(&tm, &shown) == 0);
#else
    gmtime_r(&shown, &tm);
#endif
    char expected[40];
    std::strftime(expected, sizeof expected, "%Y-%m-%d %H:%M:%S", &tm);
    REQUIRE(text({posix, 0, false}, {.minutes_east = east}).substr(0, 19) == expected);
  }
}

TEST_CASE("timebase text: an offset of a day and a 19th digit stop the program") {
  const utc_time t{};
  CHECK(vtr::testing::panics([&] { static_cast<void>(civil(t, 1440)); }));
  CHECK(vtr::testing::panics([&] { static_cast<void>(civil(t, -1440)); }));
  CHECK(vtr::testing::panics([&] { static_cast<void>(format(t, {.digits = 19})); }));
  CHECK_EQ(civil(t, 1439).hour, 23u);
}
