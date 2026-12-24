#include <cstdint>
#include <ctime>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/clock_map.hpp>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/timescale.hpp>

using namespace vtr::timebase;
using vtr::wide::Int;
using vtr::wide::UInt;

namespace {
struct rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
};
constexpr std::int64_t posix(std::int64_t y, unsigned m, unsigned d, int hh = 0, int mm = 0,
                             int ss = 0) {
  return days_from_civil(y, m, d) * 86400 + hh * 3600 + mm * 60 + ss;
}
const leap_table leaps = leap_table::builtin();
} // namespace

TEST_CASE("timebase: civil dates agree with timegm over 20,000 random days") {
  rng r{1};
  for (int i = 0; i < 20000; ++i) {
    const std::int64_t days = static_cast<std::int64_t>(r.next() % 200000) - 100000;
    const auto c = civil_from_days(days);
    REQUIRE(days_from_civil(c.year, c.month, c.day) == days);
    std::tm tm{};
    tm.tm_year = static_cast<int>(c.year - 1900);
    tm.tm_mon = static_cast<int>(c.month) - 1;
    tm.tm_mday = static_cast<int>(c.day);
#ifdef _WIN32
    REQUIRE((days < 0 || _mkgmtime(&tm) == days * 86400)); // which knows no day before 1970
#else
    REQUIRE(timegm(&tm) == days * 86400);
#endif
  }
  static_assert(days_from_civil(1970, 1, 1) == 0);
  static_assert(civil_from_days(-1) == civil_date{1969, 12, 31});
  static_assert(days_from_civil(2000, 3, 1) - days_from_civil(2000, 2, 28) == 2); // leap year
  static_assert(days_from_civil(1900, 3, 1) - days_from_civil(1900, 2, 28) == 1); // not
}

TEST_CASE("timebase: the 2016-12-31 leap second is 23:59:60 and offsets are 36 then 37") {
  const std::int64_t change = posix(2017, 1, 1);
  CHECK_EQ(leaps.size(), 28u);
  // 23:59:59 UTC, 23:59:60, then 00:00:00, as TAI seconds 36 + ..., 36 + ... + 1, 37 + ...
  const instant t59 = instant::from_seconds(change - 1 + 36);
  const instant t60 = instant::from_seconds(change + 36);
  const instant t00 = instant::from_seconds(change + 37);
  CHECK(*leaps.to_utc(t59) == (utc_time{change - 1, 0, false}));
  CHECK(*leaps.to_utc(t60) == (utc_time{change - 1, 0, true}));
  CHECK(*leaps.to_utc(t00) == (utc_time{change, 0, false}));
  CHECK_EQ(*leaps.offset_at(t59), 36);
  CHECK_EQ(*leaps.offset_at(t00), 37);
  CHECK_EQ(leaps.pending_at(instant::from_seconds(change - 3600 + 36)), 1);
  CHECK_EQ(leaps.pending_at(t60), 1);
  CHECK_EQ(leaps.pending_at(t00), 0);
  CHECK(*leaps.to_tai(utc_time{change - 1, 0, true}) == t60);
  CHECK(leaps.to_tai(utc_time{change - 2, 0, true}).error() == time_error::bad_entry);
  CHECK(leaps.to_utc(instant::from_seconds(0)).error() == time_error::before_1972);
}

TEST_CASE("timebase: UTC round trips through TAI across every leap second") {
  rng r{2};
  for (std::size_t k = 0; k < leaps.size(); ++k)
    for (int i = 0; i < 200; ++i) {
      // Instants within 3 s of each change, with random fractions.
      const std::int64_t base = leaps[k].posix + leaps[k].tai_minus_utc - 3;
      const instant t =
          instant::from_seconds(base) +
          duration::from_q64(q64(static_cast<std::int64_t>(r.next() % (6ull << 20))) << 44);
      const auto u = leaps.to_utc(t);
      if (!u)
        continue; // before the first entry
      REQUIRE(*leaps.to_tai(*u) == t);
    }
}

TEST_CASE("timebase: leap table additions are validated") {
  leap_table t = leap_table::builtin();
  CHECK(t.add(posix(2017, 1, 1), 38).error() == time_error::bad_entry);          // not later
  CHECK(t.add(posix(2030, 1, 1, 0, 0, 1), 38).error() == time_error::bad_entry); // not midnight
  CHECK(t.add(posix(2030, 1, 1), 39).error() == time_error::bad_entry);          // a 2 s step
  REQUIRE(t.add(posix(2030, 1, 1), 36).has_value()); // a negative leap second is allowed
  const std::int64_t c = posix(2030, 1, 1);
  CHECK_EQ(t.pending_at(instant::from_seconds(c - 10 + 37)), -1);
  // 23:59:59 is skipped: 23:59:58 is followed by 00:00:00.
  CHECK(*t.to_utc(instant::from_seconds(c - 2 + 37)) == (utc_time{c - 2, 0, false}));
  CHECK(*t.to_utc(instant::from_seconds(c - 1 + 37)) == (utc_time{c, 0, false}));
}

TEST_CASE("timebase: GPS, Galileo and BeiDou epochs and weeks") {
  // GPS week 0 starts at 1980-01-06 00:00:00 UTC (TAI - UTC was 19 s).
  const instant gps0 = *leaps.to_tai(utc_time{posix(1980, 1, 6), 0, false});
  CHECK(to_gnss(gps, gps0) == (gnss_week_time{0, 0, 0}));
  // GPS week 1024 starts at Galileo week 0.
  const instant w1024 = from_gnss(gps, {1024, 0, 0});
  CHECK(to_gnss(galileo, w1024) == (gnss_week_time{0, 0, 0}));
  // BeiDou week 0 starts at 2006-01-01 00:00:00 UTC; BDT = GPS - 14 s.
  const instant bdt0 = *leaps.to_tai(utc_time{posix(2006, 1, 1), 0, false});
  CHECK(to_gnss(beidou, bdt0) == (gnss_week_time{0, 0, 0}));
  CHECK(to_gnss(gps, bdt0).tow_seconds % 60 == 14);
  // 10-bit week rollover: truncated week 5 near full week 2047 is 2053.
  CHECK_EQ(unwrap(5, 10, 2047), 2053);
  CHECK_EQ(unwrap(1020, 10, 2050), 2044);
  CHECK_EQ(unwrap(3, 13, 2400), 3);
  CHECK_EQ(unwrap(8000, 13, 8300), 8000);
  CHECK_EQ(unwrap(100, 13, 8300), 8292);
}

TEST_CASE("timebase: unwrap finds the value nearest the pivot for any width") {
  rng r{3};
  for (int i = 0; i < 50000; ++i) {
    const unsigned bits = 1 + static_cast<unsigned>(r.next() % 40);
    const std::int64_t mod = std::int64_t{1} << bits;
    const auto full = static_cast<std::int64_t>(r.next() % (1ull << 50)) - (std::int64_t{1} << 49);
    // A pivot strictly within half a wrap of the true value: |off| < mod / 2.
    const std::int64_t off =
        bits == 1 ? 0
                  : static_cast<std::int64_t>(r.next() % static_cast<std::uint64_t>(mod - 1)) -
                        (mod / 2 - 1);
    REQUIRE(unwrap(static_cast<std::uint64_t>(full), bits, full + off) == full);
  }
  // Exactly half a wrap away, the later candidate wins.
  CHECK_EQ(unwrap(0, 4, 8), 16);
  CHECK_EQ(unwrap(0, 4, -8), 0);
}

TEST_CASE("timebase: binary fixed point round trips and rounds to nearest") {
  // 32.32 (NTP's timestamp form) and 16.16 (its short form), from Q64.64 seconds.
  CHECK(to_binary_fixed<32>(duration::ratio(1, 2).v) == Int<128>(std::int64_t{1} << 31));
  CHECK(to_binary_fixed<16>(duration::seconds(3).v) == Int<128>(3 << 16));
  CHECK(to_binary_fixed<32>(q64(1) << 31) == Int<128>(1));     // half a unit rounds up
  CHECK(to_binary_fixed<32>(-(q64(1) << 31)) == Int<128>(-1)); // ties away from zero
  rng r{4};
  for (int i = 0; i < 20000; ++i) {
    const q64 v = q64(UInt<128>(r.next()) << 40 | UInt<128>(r.next() >> 24)) - (q64(1) << 100);
    const q64 back = from_binary_fixed<32>(to_binary_fixed<32>(v));
    const q64 err = back - v;
    REQUIRE(err <= q64(1) << 31);
    REQUIRE(-err <= q64(1) << 31);
    REQUIRE(from_binary_fixed<32>(to_binary_fixed<32>(back)) == back); // exact once on grid
  }
  // An NTP-style era: seconds since an epoch, truncated to 32 bits, unwrapped about a
  // pivot 2036 years on.
  const std::int64_t s = (std::int64_t{1} << 32) + 100; // just past the first rollover
  CHECK_EQ(unwrap(static_cast<std::uint32_t>(s), 32, (std::int64_t{1} << 32) - 1000), s);
}

TEST_CASE("timebase: a rounded shift is the rounded division by the power of two") {
  using W = Int<256>;
  rng r{9};
  for (int i = 0; i < 20000; ++i) {
    // Of every width up to 255 bits and both signs; one in four on a tie or next to one.
    UInt<256> m = UInt<256>(r.next()) << 192 | UInt<256>(r.next()) << 128 |
                  UInt<256>(r.next()) << 64 | UInt<256>(r.next());
    m = m >> static_cast<std::size_t>(1 + r.next() % 255);
    const auto check = [&]<std::size_t Bits>() {
      UInt<256> n = m;
      if (i % 4 == 0)
        n = ((m >> Bits) << Bits) + (UInt<256>(1u) << (Bits - 1)) - UInt<256>(r.next() % 2);
      const W value = r.next() % 2 == 0 ? W(n) : -W(n);
      REQUIRE(detail::shift_nearest<Bits>(value) == detail::div_nearest(value, W(1) << Bits));
      REQUIRE((value >> Bits) == detail::div_floor(value, W(1) << Bits));
    };
    check.template operator()<1>();
    check.template operator()<64>();
    check.template operator()<96>();
  }
  // The ends of the type: the half added to the largest magnitude carries into no lost bit.
  const q64 lowest = q64(UInt<128>(1u) << 127);
  CHECK(detail::shift_nearest<64>(lowest) == -(q64(1) << 63));
  CHECK(detail::shift_nearest<64>(-(lowest + q64(1))) == (q64(1) << 63));
}

TEST_CASE("timebase: whole nanoseconds round down, or to nearest with ties away from zero") {
  for (const std::int64_t whole : {std::int64_t{0}, std::int64_t{7}, std::int64_t{-7},
                                   std::int64_t{1'800'000'000'123'456'789}}) {
    const duration exact = duration::nanoseconds(whole); // within 2^-65 s of it
    const duration third = duration::ratio(1, 3'000'000'000);
    CHECK_EQ((exact + third).ns_floor(), whole);
    CHECK_EQ((exact - third).ns_floor(), whole - 1);
    CHECK_EQ((exact + third).ns_nearest(), whole);
    CHECK_EQ((exact - third).ns_nearest(), whole);
    CHECK_EQ((exact + third + third).ns_nearest(), whole + 1);
    CHECK_EQ((exact - third - third).ns_nearest(), whole - 1);
  }
  const duration tie = duration::from_q64(q64(std::int64_t{1} << 54)); // 976,562.5 ns
  CHECK_EQ(tie.ns_nearest(), 976'563);
  CHECK_EQ((-tie).ns_nearest(), -976'563);
  CHECK_EQ((-tie).ns_floor(), -976'563);
}

TEST_CASE("timebase: decimal splits carry exactly (nanoseconds and 2^-16 ns)") {
  rng r{5};
  for (int i = 0; i < 20000; ++i) {
    const q64 v = q64(UInt<128>(r.next() >> 20) << 64 | UInt<128>(r.next()));
    const auto p = split_decimal(v, 1'000'000'000, 16);
    REQUIRE(p.units < 1'000'000'000u);
    REQUIRE(p.sub < 65536u);
    // Back to within half a sub-unit (2^-17 ns) plus 2^-64 s.
    const q64 back = join_decimal(p.seconds, static_cast<std::int64_t>(p.units),
                                  static_cast<std::int64_t>(p.sub), 1'000'000'000, 16);
    const q64 err = back - v;
    const q64 lim = (duration::nanoseconds(1).v >> 17) + q64(1);
    REQUIRE(err <= lim);
    REQUIRE(-err <= lim);
  }
  // A fraction that rounds up to a whole second carries into the seconds.
  CHECK(split_decimal((q64(5) << 64) + q64(UInt<128>(~0ull)), 1'000'000'000, 16) ==
        (decimal_parts{6, 0, 0}));
  // Units and sub-units of any sign join (a correction added to a timestamp).
  CHECK(join_decimal(5, 999'999'999, 65536, 1'000'000'000, 16) == q64(6) << 64);
  CHECK(join_decimal(5, 0, -65536, 1'000'000'000, 16) ==
        (q64(5) << 64) - duration::nanoseconds(1).v);
  CHECK_EQ(to_scaled(duration::nanoseconds(-3), 1'000'000'000, 16), -3 * 65536);
  CHECK(from_scaled(65536 * 1000, 1'000'000'000, 16) == duration::nanoseconds(1000));
  CHECK_EQ(to_scaled(duration::seconds(1'000'000), 1'000'000'000, 16), INT64_MAX);
  CHECK_EQ(to_scaled(-duration::seconds(1'000'000), 1'000'000'000, 16), INT64_MIN);
}

TEST_CASE("timebase: counter extension follows wraps both ways") {
  counter_extender<32> e;
  CHECK_EQ(e.update(0xfffffff0u), 0xfffffff0LL);
  CHECK_EQ(e.update(0x10u), 0x100000010LL);
  CHECK_EQ(e.extend(0xfffffff8u), 0xfffffff8LL); // an earlier capture
  CHECK_EQ(e.update(0x8u), 0x100000008LL);       // backwards a little
  rng r{6};
  counter_extender<16> e16;
  std::int64_t truth = 12345;
  e16.update(static_cast<std::uint64_t>(truth));
  for (int i = 0; i < 100000; ++i) {
    truth += static_cast<std::int64_t>(r.next() % 65535) - 32767; // under half a wrap
    REQUIRE(e16.update(static_cast<std::uint64_t>(truth)) == truth);
  }
}

TEST_CASE("timebase: a counter map equals exact rational time to 2^-64 s") {
  // A 240 MHz counter: t = n / 240e6 s. apply() is round(n 2^64 / 240e6) / 2^64 up to the
  // period's own 2^-128 error times n.
  const counter_map m(0, instant{}, period_from_hz(240'000'000));
  rng r{7};
  for (int i = 0; i < 20000; ++i) {
    const auto n = static_cast<std::int64_t>(r.next() >> 14) - (std::int64_t{1} << 49);
    using W = Int<256>;
    const W exact = detail::div_nearest(W(n) << 64, W(240'000'000));
    const W got = W(m.apply(n).v);
    const W diff = got - exact;
    REQUIRE(diff <= W(1));
    REQUIRE(diff >= W(-1));
    // inverse gives back the count apply() mapped (its fraction a sliver past it, or 0
    // when the real count fell just short of it), and one 2^-64 s earlier the count before.
    const auto c = m.inverse(m.apply(n));
    REQUIRE(c.count == n);
    REQUIRE(c.fraction < (1ull << 40));
    const auto before = m.inverse(m.apply(n) - duration::from_q64(q64(1)));
    REQUIRE(before.count == n - 1);
  }
}

TEST_CASE("timebase: changing a counter map's period keeps time continuous") {
  counter_map m(1000, instant::from_seconds(50), period_from_hz(10'000'000));
  const instant before = m.apply(5'000'000);
  m.set_period(5'000'000, period_from_ratio(1'000'001, 10'000'000'000'000)); // +1e-6 slower
  CHECK(m.apply(5'000'000) == before);
  // One second of counts later the time has advanced 1 s + 1 us.
  const duration d = m.apply(15'000'000) - before;
  CHECK_EQ(d.ns_nearest(), 1'000'001'000LL);
  // Scheduling: the count at which a time occurs.
  const auto c = m.inverse(before + duration::ratio(1, 2));
  CHECK_EQ(c.count, 5'000'000 + 4'999'995);
  m.step(duration::nanoseconds(-100));
  CHECK((m.apply(5'000'000) - before) == duration::nanoseconds(-100));
}

TEST_CASE("timebase: rate maps compose and invert") {
  const rate_map a(instant::from_seconds(10), instant::from_seconds(20), ppb(250));
  const rate_map b(instant::from_seconds(30), instant::from_seconds(5), ppb(-1'000));
  const rate_map ab = b.after(a);
  rng r{8};
  for (int i = 0; i < 10000; ++i) {
    const instant t = instant::from_seconds(static_cast<std::int64_t>(r.next() % 10'000'000)) +
                      duration::from_q64(q64(UInt<128>(r.next())));
    const instant seq = b.apply(a.apply(t));
    const instant comp = ab.apply(t);
    REQUIRE(((seq - comp).v <= q64(4)) && ((comp - seq).v <= q64(4)));
    const instant back = a.inverse(a.apply(t));
    REQUIRE(((back - t).v <= q64(2)) && ((t - back).v <= q64(2)));
  }
  // +250 ppb over 1e6 s is 0.25 s.
  CHECK(a.apply(instant::from_seconds(1'000'010)) - instant::from_seconds(1'000'020) ==
        duration::ratio(1, 4));
}

TEST_CASE("timebase: a slew is monotonic, bounded in rate and exact at its end") {
  const instant start = instant::from_seconds(1000);
  // -3/2048 s at 2^-11 (488 ppm): exactly 3 s of slewing.
  const duration offset = duration::ratio(-3, 2048);
  const slew s(start, offset, fraction96(UInt<128>(1u) << 85));
  CHECK(s.end() == start + duration::seconds(3));
  CHECK(s.correction(start) == duration{});
  CHECK(s.correction(start + duration::ratio(3, 2)) == duration::ratio(-3, 4096));
  CHECK(s.correction(s.end()) == offset);
  CHECK(s.correction(s.end() + duration::seconds(100)) == offset);
  // A rate that is not a power of two: the end is the first instant with the full offset.
  const slew s2(start, duration::nanoseconds(-1'500'000), ppb(500'000));
  CHECK(s2.correction(s2.end()) == duration::nanoseconds(-1'500'000));
  CHECK(s2.correction(s2.end() - duration::from_q64(q64(1))) != duration::nanoseconds(-1'500'000));
  instant last = s.apply(start - duration::ratio(1001, 1000));
  for (int ms = -1000; ms < 5000; ++ms) {
    const instant t = start + duration::ratio(ms, 1000);
    const instant c = s.apply(t);
    REQUIRE(c > last); // never steps back, never stalls
    last = c;
  }
}

TEST_CASE("timebase: each time error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(time_error::before_1972, time_error::table_full), "");
}
