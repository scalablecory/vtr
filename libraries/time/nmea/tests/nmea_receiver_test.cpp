// nmea::receiver: what it answers and when it has no answer, dates past a rollover, leap
// seconds, disagreements, the pulse, and how often the truth is within what it says.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include <vtr/nmea/receiver.hpp>
#include <vtr/nmea/writer.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr::nmea;
namespace time_ = vtr::time;
namespace timebase = vtr::timebase;
using timebase::ms;
using timebase::s;
using timebase::us;

namespace {
// `body` as a sentence with its checksum and line end.
std::string line(std::string_view body) {
  char end[8];
  std::snprintf(end, sizeof end, "*%02X\r\n", checksum(body));
  return "$" + std::string(body) + end;
}
constexpr time_::instant at(double seconds) {
  return {static_cast<std::int64_t>(seconds * 1e9 + 0.5)};
}
// RMC and GGA of a receiver at Cologne that hears nine satellites, `posix` of UTC.
std::string rmc_of(std::int64_t posix, const char* knots = "0.0", char status = 'A') {
  const auto c = timebase::civil({posix, 0, false});
  char body[120];
  if (status == 'A')
    std::snprintf(body, sizeof body,
                  "GNRMC,%02u%02u%02u.000,A,5056.4814,N,00657.4984,E,%s,90.0,%02u%02u%02u,,,A",
                  c.hour, c.minute, c.second, knots, c.day, c.month,
                  static_cast<unsigned>(c.year % 100));
  else
    std::snprintf(body, sizeof body, "GNRMC,,V,,,,,,,,,,N");
  return line(body);
}
constexpr std::int64_t noon = timebase::days_from_civil(2026, 12, 24) * 86400 + 12 * 3600;
constexpr receiver_config sure{.released = {2026, 12, 1}, .knows_leap_seconds = true};
std::string shown(const receiver& gps, time_::instant now) {
  const auto t = gps.time(now);
  return t ? std::string(timebase::format(t->utc, {.digits = 3}).view()) : describe(t.error());
}
bool near(double a, double b, double within) { return std::fabs(a - b) <= within; }
} // namespace

TEST_CASE("receiver: before the first position each cause has its own answer") {
  receiver gps(sure);
  CHECK(gps.position(at(1)).error() == no_answer::nothing_yet);
  CHECK(gps.time(at(1)).error() == no_answer::nothing_yet);
  CHECK(!gps.feed("\x80\x81garbage\r\n", at(1)));
  CHECK(gps.position(at(1)).error() == no_answer::no_sentence);
  CHECK(gps.feed(rmc_of(noon, "0", 'V'), at(2)));
  CHECK(gps.position(at(2)).error() == no_answer::no_fix);
  CHECK(gps.time(at(2)).error() == no_answer::no_fix);
  CHECK(gps.position(at(7.5)).error() == no_answer::silent);
  CHECK(
      gps.feed(line("GNGGA,120000.000,5056.4814,N,00657.4984,E,1,09,0.8,55.0,M,46.0,M,,"), at(8)));
  CHECK(gps.position(at(8)).has_value());
  CHECK(gps.time(at(8)).error() == no_answer::no_date);
}

TEST_CASE("receiver: each cause in words that differ") {
  using enum no_answer;
  const no_answer all[] = {nothing_yet, no_sentence, no_fix, no_date, silent};
  for (const no_answer a : all)
    for (const no_answer b : all)
      CHECK_EQ(a == b, std::string_view(describe(a)) == describe(b));
}

TEST_CASE("receiver: a position with its height, speed and course, and how good it is") {
  receiver gps(sure);
  CHECK(gps.feed(rmc_of(noon, "10.0"), at(10)));
  auto here = gps.position(at(10));
  REQUIRE(here.has_value());
  CHECK(near(here->latitude, 50.94135667, 1e-8));
  CHECK(near(here->longitude, 6.95830667, 1e-8));
  CHECK(near(*here->kmh, 18.52, 1e-9));
  CHECK(near(*here->course, 90, 1e-9));
  CHECK(!here->height_m.has_value());
  // No sentence has told how the satellites stand: 50 m, and a second at 18.52 km/h.
  CHECK(near(here->within_metres, 50 + 18.52 / 3.6, 1e-9));
  CHECK(here->reckoned);

  gps.feed(line("GNGGA,120000.000,5056.4814,N,00657.4984,E,1,09,0.8,55.5,M,46.0,M,,"), at(10));
  gps.feed(line("GNVTG,,T,,M,0.0,N,0.0,K,A"), at(10));
  here = gps.position(at(10));
  CHECK(near(here->within_metres, 8, 1e-9));
  CHECK(near(*here->height_m, 55.5, 1e-9));
  CHECK_EQ(*here->kmh, 0.0);
  CHECK(!here->course.has_value());

  gps.feed(line("GNGST,120000.000,1.2,,,,3.0,4.0,9.0"), at(10));
  here = gps.position(at(10));
  CHECK(near(here->within_metres, 10, 1e-12)); // twice the root of 9 + 16
  CHECK(!here->reckoned);
}

TEST_CASE("receiver: a position counts for five seconds, and a moving one grows less sure") {
  receiver gps(sure);
  gps.feed(rmc_of(noon, "20.0"), at(10));
  CHECK(near(gps.position(at(14))->within_metres, 50 + 5 * 20 * 1.852 / 3.6, 1e-9));
  CHECK(gps.position(at(15)).has_value());
  CHECK(gps.position(at(15.001)).error() == no_answer::silent);
  receiver patient({.released = {2026, 12, 1}, .keeps_for = s(60)});
  patient.feed(rmc_of(noon), at(10));
  CHECK(patient.position(at(70)).has_value());
}

TEST_CASE("receiver: a position that is reckoned, typed in or simulated is none") {
  for (const char* body : {"GNRMC,120000.000,A,5056.4814,N,00657.4984,E,0.0,,241226,,,E",
                           "GNRMC,120000.000,A,5056.4814,N,00657.4984,E,0.0,,241226,,,M",
                           "GNRMC,120000.000,A,5056.4814,N,00657.4984,E,0.0,,241226,,,S",
                           "GNGGA,120000.000,5056.4814,N,00657.4984,E,0,00,,,M,,M,,",
                           "GNGGA,120000.000,5056.4814,N,00657.4984,E,6,09,0.8,55.5,M,46.0,M,,",
                           "GNGLL,5056.4814,N,00657.4984,E,120000.000,A,E",
                           "GNGLL,5056.4814,N,00657.4984,E,120000.000,A,M",
                           "GNGLL,5056.4814,N,00657.4984,E,120000.000,V,N",
                           "GNGNS,120000.000,5056.4814,N,00657.4984,E,NE,09,0.8,55.5,46.0,,"}) {
    receiver gps(sure);
    gps.feed(line(body), at(1));
    CHECK(!gps.position(at(1)).has_value());
    CHECK(!gps.time(at(1)).has_value());
  }
  for (const char* body : {"GNGLL,5056.4814,N,00657.4984,E,120000.000,A,A",
                           "GNGNS,120000.000,5056.4814,N,00657.4984,E,NA,09,0.8,55.5,46.0,,"}) {
    receiver gps(sure);
    gps.feed(line(body), at(1));
    CHECK(gps.position(at(1)).has_value());
  }
}

TEST_CASE("receiver: feed is true once for each second, whatever sentences it comes in") {
  receiver gps(sure);
  int news = 0;
  for (int i = 0; i < 5; ++i) {
    news += gps.feed(rmc_of(noon + i), at(10 + i));
    news += gps.feed(line("GNVTG,,T,,M,0.0,N,0.0,K,A"), at(10.1 + i));
    const auto c = timebase::civil({noon + i, 0, false});
    news += gps.feed(line("GNZDA,12000" + std::to_string(c.second) + ".000,24,12,2026,00,00"),
                     at(10.2 + i));
  }
  CHECK_EQ(news, 5);
  // Without a fix, and so without a time.
  receiver indoors(sure);
  news = 0;
  for (int i = 0; i < 5; ++i) {
    news += indoors.feed(rmc_of(noon, "", 'V'), at(10 + i));
    news += indoors.feed(line("GNGGA,,,,,,0,00,,,M,,M,,"), at(10.1 + i));
  }
  CHECK_EQ(news, 5);
}

TEST_CASE("receiver: a byte at a time and in one piece give the same") {
  const std::string all = rmc_of(noon) + line("GNVTG,,T,,M,0.0,N,0.0,K,A");
  receiver whole(sure), bytes(sure), spans(sure);
  whole.feed(all, at(10));
  for (const char c : all)
    bytes.feed(c, at(10));
  spans.feed(std::as_bytes(std::span(all)), at(10));
  CHECK_EQ(shown(whole, at(11)), "2026-12-24 12:00:01.000");
  CHECK_EQ(shown(bytes, at(11)), shown(whole, at(11)));
  CHECK_EQ(shown(spans, at(11)), shown(whole, at(11)));
  CHECK_EQ(bytes.position(at(11))->latitude, whole.position(at(11))->latitude);
}

TEST_CASE("receiver: the time goes on between sentences and after the last") {
  receiver gps(sure);
  gps.feed(rmc_of(noon), at(100));
  CHECK_EQ(shown(gps, at(100.25)), "2026-12-24 12:00:00.250");
  CHECK_EQ(gps.time(at(100))->good_to.seconds(), 1.0);
  CHECK(gps.time(at(100))->tai == timebase::instant::from_seconds(noon + 37));
  // An hour: 100 parts in a million of it more.
  CHECK_EQ(shown(gps, at(3700)), "2026-12-24 13:00:00.000");
  CHECK(near(gps.time(at(3700))->good_to.seconds(), 1.36, 1e-9));
  // A moment before the sentence came.
  CHECK_EQ(shown(gps, at(99.5)), "2026-12-24 11:59:59.500");
  receiver good(
      {.released = {2026, 12, 1}, .clock = timebase::per_million(1), .knows_leap_seconds = true});
  good.feed(rmc_of(noon), at(100));
  CHECK(near(good.time(at(3700))->good_to.seconds(), 1.0036, 1e-9));
}

TEST_CASE("receiver: a date before the program was made is one whose week count wrapped") {
  receiver gps({.released = {2026, 6, 1}});
  // It says 5 November 2006.
  gps.feed(line("GNRMC,110045.000,A,5128.6674,N,00000.0210,W,2.6,270.4,051106,,,A"), at(1));
  CHECK_EQ(shown(gps, at(1)), "2026-06-21 11:00:45.000");
  receiver twice({.released = {2046, 1, 1}});
  twice.feed(line("GNRMC,110045.000,A,5128.6674,N,00000.0210,W,2.6,270.4,051106,,,A"), at(1));
  CHECK_EQ(shown(twice, at(1)), "2046-02-04 11:00:45.000");
  // A day before is a time zone, not a rollover.
  receiver today({.released = {2026, 12, 25}});
  today.feed(rmc_of(noon), at(1));
  CHECK_EQ(shown(today, at(1)), "2026-12-24 12:00:00.000");
}

TEST_CASE("receiver: ZDA gives the time while another sentence has a fix") {
  receiver gps(sure);
  const std::string zda = line("GNZDA,120000.000,24,12,2026,00,00");
  gps.feed(zda, at(1));
  CHECK(!gps.time(at(1)).has_value());
  gps.feed(line("GNGGA,120001.000,5056.4814,N,00657.4984,E,1,09,0.8,55.5,M,46.0,M,,"), at(2));
  gps.feed(line("GNZDA,120001.000,24,12,2026,00,00"), at(2.2));
  // It came with the GGA, so the second is counted from there.
  CHECK_EQ(shown(gps, at(2.5)), "2026-12-24 12:00:01.500");
}

TEST_CASE("receiver: until the leap seconds are known the time is good to 3 s more") {
  receiver_config cold{.released = {2026, 12, 1}};
  receiver gps(cold);
  gps.feed(rmc_of(noon), at(0));
  CHECK_EQ(gps.time(at(0))->good_to.seconds(), 4.0);
  // Twelve and a half minutes with a fix, and one without a break.
  for (int i = 1; i < 750; ++i)
    gps.feed(rmc_of(noon + i), at(i));
  CHECK(!gps.leaps_known());
  gps.feed(rmc_of(noon + 750), at(750));
  CHECK(gps.leaps_known());
  CHECK_EQ(gps.time(at(750))->good_to.seconds(), 1.0);

  receiver broken(cold);
  for (int i = 0; i < 1000; ++i)
    if (i < 400 || i > 410)
      broken.feed(rmc_of(noon + i), at(i));
  CHECK(!broken.leaps_known());

  // The receiver's word goes before the clock's.
  receiver says(cold);
  says.feed(line("PSTMUTC,120000.000,24122026,1482148800,18,2"), at(0));
  CHECK(says.leaps_known());
  says.feed(line("PSTMUTC,120000.000,24122026,1482148800,18,1"), at(0));
  CHECK(!says.leaps_known());
  for (int i = 1; i < 800; ++i)
    says.feed(rmc_of(noon + i), at(i));
  CHECK(!says.leaps_known());
}

TEST_CASE("receiver: one wrong time moves nothing, and ten that agree are followed") {
  receiver gps(sure);
  int i = 0;
  for (; i < 5; ++i)
    gps.feed(rmc_of(noon + i), at(i));
  gps.feed(rmc_of(noon + i + 3), at(i)); // three seconds ahead, once
  CHECK_EQ(shown(gps, at(i)), "2026-12-24 12:00:05.000");
  CHECK(gps.time(at(i))->good_to.seconds() >= 4.0);
  ++i;
  gps.feed(rmc_of(noon + i), at(i));
  CHECK_EQ(gps.time(at(i))->good_to.seconds(), 1.0);
  CHECK(!gps.jumped().has_value());

  const int from = i + 1;
  for (i = from; i < from + 9; ++i) {
    gps.feed(rmc_of(noon + i - 2), at(i));
    CHECK_EQ(gps.time(at(i))->utc.posix, noon + i); // not yet
    CHECK(gps.time(at(i))->good_to.seconds() >= 3.0);
    CHECK(!gps.jumped().has_value());
  }
  gps.feed(rmc_of(noon + i - 2), at(i));
  CHECK_EQ(gps.time(at(i))->utc.posix, noon + i - 2);
  CHECK_EQ(gps.time(at(i))->good_to.seconds(), 1.0);
  const auto step = gps.jumped();
  REQUIRE(step.has_value());
  CHECK(near(step->behind().seconds(), 2, 1e-3));
  CHECK(!gps.jumped().has_value()); // told once
}

TEST_CASE("receiver: wrong times that do not agree with each other are never followed") {
  receiver gps(sure);
  gps.feed(rmc_of(noon), at(0));
  for (int i = 1; i < 100; ++i)
    gps.feed(rmc_of(noon + i + (i % 2 ? 40 : 90)), at(i));
  CHECK_EQ(gps.time(at(99))->utc.posix, noon + 99);
  CHECK(gps.time(at(99))->good_to.seconds() >= 90.0);
  CHECK(!gps.jumped().has_value());
}

TEST_CASE("receiver: 23:59:60 is a moment of its own when the table knows it") {
  auto table = timebase::leap_table::builtin();
  const std::int64_t change = timebase::days_from_civil(2027, 1, 1) * 86400;
  REQUIRE(table.add(change, 38).has_value());
  receiver gps({.released = {2026, 12, 1}, .knows_leap_seconds = true, .leap_seconds = &table});
  gps.feed(rmc_of(change - 1), at(10));
  CHECK_EQ(shown(gps, at(11)), "2026-12-31 23:59:60.000");
  gps.feed(line("GNRMC,235960.000,A,5056.4814,N,00657.4984,E,0.0,,311226,,,A"), at(11));
  CHECK_EQ(shown(gps, at(11.5)), "2026-12-31 23:59:60.500");
  CHECK_EQ(gps.time(at(11.5))->good_to.seconds() < 1.1, true);
  gps.feed(rmc_of(change), at(12));
  CHECK_EQ(shown(gps, at(12)), "2027-01-01 00:00:00.000");
  CHECK(!gps.jumped().has_value());
  // One that the table does not know: covered, and followed after ten seconds.
  receiver old(sure);
  old.feed(rmc_of(change - 1), at(10));
  old.feed(line("GNRMC,235960.000,A,5056.4814,N,00657.4984,E,0.0,,311226,,,A"), at(11));
  for (int i = 0; i < 10; ++i) {
    old.feed(rmc_of(change + i), at(12 + i));
    const double off = static_cast<double>(old.time(at(12 + i))->utc.posix - (change + i));
    CHECK(std::fabs(off) + 0 <= old.time(at(12 + i))->good_to.seconds());
  }
  CHECK_EQ(old.time(at(21))->utc.posix, change + 9);
  CHECK(old.jumped().has_value());
}

TEST_CASE("receiver: with its pulse the time is as good as the pulse was caught") {
  receiver gps(sure);
  gps.pulse(at(100), {.caught_within = us(5)});
  gps.feed(rmc_of(noon), at(100.4));
  CHECK_EQ(shown(gps, at(100.5)), "2026-12-24 12:00:00.500");
  CHECK(near(gps.time(at(100.5))->good_to.us(), 5 + 50, 1e-6));
  // The next one needs no sentence.
  gps.pulse(at(101), {.caught_within = us(5)});
  CHECK(near(gps.time(at(101))->good_to.us(), 5, 1e-6));
  CHECK_EQ(shown(gps, at(101)), "2026-12-24 12:00:01.000");
  // One without its pulse does not make it worse, and one that is no pulse is not used.
  gps.feed(rmc_of(noon + 2), at(102.4));
  CHECK(gps.time(at(102.4))->good_to.us() < 200);
  gps.pulse(at(102.7), {.caught_within = us(5)});
  CHECK_EQ(shown(gps, at(103)), "2026-12-24 12:00:03.000");
  // A second too many in the sentences shows.
  gps.feed(rmc_of(noon + 5), at(104.4));
  CHECK_EQ(shown(gps, at(104.4)), "2026-12-24 12:00:04.400");
  CHECK(gps.time(at(104.4))->good_to.seconds() >= 1.0);
}

TEST_CASE("receiver: second() names the pulse before the newest sentences, for a second") {
  receiver gps(sure);
  CHECK(!gps.second(at(1)).has_value());
  gps.feed(rmc_of(noon), at(100.4));
  REQUIRE(gps.second(at(101)).has_value());
  CHECK(*gps.second(at(101)) == timebase::instant::from_seconds(noon + 37));
  CHECK(!gps.second(at(101.4)).has_value());
  gps.feed(line("GNRMC,120001.200,A,5056.4814,N,00657.4984,E,0.0,,241226,,,A"), at(101.5));
  CHECK(!gps.second(at(101.5)).has_value()); // of a receiver that sends five a second
}

TEST_CASE("receiver: a clock that goes back is counted and changes nothing") {
  receiver gps(sure);
  gps.feed(rmc_of(noon), at(100));
  CHECK(!gps.feed(rmc_of(noon + 50), at(99)));
  gps.pulse(at(98), {.caught_within = us(5)});
  CHECK_EQ(gps.went_back(), 2u);
  CHECK_EQ(shown(gps, at(100)), "2026-12-24 12:00:00.000");
}

TEST_CASE("receiver: a configuration that cannot be stops the program") {
  using vtr::testing::panics;
  CHECK(panics([] { receiver gps({.released = {2026, 13, 1}}); }));
  CHECK(panics([] { receiver gps({.released = {2026, 2, 29}}); }));
  CHECK(panics([] { receiver gps({.released = {2026, 1, 1}, .keeps_for = s(0)}); }));
  CHECK(panics([] { receiver gps({.released = {2026, 1, 1}, .keeps_for = s(NAN)}); }));
  CHECK(
      panics([] { receiver gps({.released = {2026, 1, 1}, .clock = timebase::per_million(-1)}); }));
  CHECK(panics([] { receiver(sure).pulse(at(1), {.caught_within = us(-1)}); }));
  CHECK(panics([] { receiver(sure).pulse(at(1), {.caught_within = s(NAN)}); }));
  CHECK(!std::is_default_constructible_v<receiver_config>);
  CHECK(!std::is_default_constructible_v<pulse_quality>);
  CHECK(sizeof(receiver) <= 1100);
}

// ---- How often the truth is within the figure ----

namespace {
struct world {
  double clock_off = 60e-6; // the machine's clock runs fast by this
  bool pulses = false;      // caught up to 4 us late
  int silent_from = 0, silent_to = 0;
  int wrong_from = 0;       // from here the receiver is two seconds behind the truth,
  int right_from = 1 << 30; // and from here right again
  bool cold = false;        // the first 700 s it does not know the leap seconds: 2 s off
};
// The share of 6 h, asked each 7 s, in which the truth was within good_to.
double share_within(const world& w, int seconds = 21600) {
  vtr::random::seeded_source chance(1);
  const auto uniform = [&] {
    std::array<std::byte, 4> b;
    static_cast<void>(chance.fill(b));
    std::uint32_t v = 0;
    for (const std::byte x : b)
      v = v << 8 | std::to_integer<std::uint32_t>(x);
    return v / 4294967296.0;
  };
  receiver gps({.released = {2026, 12, 1}, .knows_leap_seconds = !w.cold});
  const auto clock = [&](double truth) { return at(1000 + truth * (1 + w.clock_off)); };
  int asked = 0, within = 0;
  for (int i = 0; i < seconds; ++i) {
    if (i < w.silent_from || i >= w.silent_to) {
      if (w.pulses)
        gps.pulse(clock(i + 4e-6 * uniform()), {.caught_within = us(5)});
      int error = i >= w.wrong_from && i < w.right_from && w.wrong_from != 0 ? -2 : 0;
      if (w.cold && i < 700)
        error = 2;
      gps.feed(rmc_of(noon + i + error), clock(i + 0.15 + 0.3 * uniform()));
    }
    if (i % 7 != 0)
      continue;
    const double truth = i + 0.5 + 0.49 * uniform();
    const auto t = gps.time(clock(truth));
    if (!t)
      continue;
    ++asked;
    const double says =
        static_cast<double>(t->utc.posix - noon) + static_cast<double>(t->utc.fraction) * 0x1p-64;
    within += std::fabs(says - truth) <= t->good_to.seconds();
  }
  return asked < 100 ? 0 : static_cast<double>(within) / asked;
}
} // namespace

TEST_CASE("receiver: the truth is within good_to 19 times in 20, in each row of the table") {
  const auto row = [](const char* what, const world& w) {
    const double share = share_within(w);
    std::printf("  %-44s %6.2f%%\n", what, share * 100);
    CHECK(share >= 0.95);
  };
  row("sentences only", {});
  row("with the pulse", {.pulses = true});
  row("a machine's clock 100 parts in a million off", {.clock_off = -100e-6, .pulses = true});
  row("four hours of silence", {.silent_from = 3600, .silent_to = 18000});
  row("the same with the pulse", {.pulses = true, .silent_from = 3600, .silent_to = 18000});
  row("two seconds wrong for a while, then right", {.wrong_from = 7200, .right_from = 7209});
  row("the leap seconds unknown at first", {.cold = true});
  row("the same with the pulse", {.pulses = true, .cold = true});
}

TEST_CASE("receiver: the place is within within_metres 19 times in 20") {
  // An error of 5 m in the distance to each satellite, spread by HDOP over two directions.
  vtr::random::seeded_source chance(2);
  const auto gauss = [&] {
    double sum = -6;
    for (int k = 0; k < 12; ++k) {
      std::array<std::byte, 2> b;
      static_cast<void>(chance.fill(b));
      sum += (std::to_integer<unsigned>(b[0]) * 256 + std::to_integer<unsigned>(b[1])) / 65536.0;
    }
    return sum;
  };
  for (const double hdop : {0.6, 1.0, 2.5}) {
    int within = 0;
    char body[120];
    for (int i = 0; i < 2000; ++i) {
      receiver gps(sure);
      std::snprintf(body, sizeof body,
                    "GNGGA,120000.000,5000.0000,N,00700.0000,E,1,09,%.1f,55.5,M,46.0,M,,", hdop);
      gps.feed(line(body), at(1));
      const double north = 5 * hdop / std::sqrt(2.0) * gauss();
      const double east = 5 * hdop / std::sqrt(2.0) * gauss();
      within += std::hypot(north, east) <= gps.position(at(1))->within_metres;
    }
    CHECK(within >= 1900);
  }
}
