// web::wall_clock (wall_clock.hpp): no time with neither a seed nor an adjustment, the
// RTC's time from a seed, NTP's from the first adjustment and past the holdover, each
// reading's quality, a step and a slew applied to the raw clock, Unix time through the leap
// table, the router's Date source, and the service's hooks.
#include <cstdint>
#include <optional>
#include <vtr/ntp/discipline.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/wall_clock.hpp>

namespace web = vtr::web;
namespace ntp = vtr::ntp;

namespace {
const vtr::timebase::leap_table leaps = vtr::timebase::leap_table::builtin();

// The host's raw clock: nanoseconds a test sets.
struct raw_clock {
  std::int64_t ns = 0;
  static std::int64_t read(const void* ctx) noexcept {
    return static_cast<const raw_clock*>(ctx)->ns;
  }
};

constexpr std::int64_t s = 1'000'000'000;
// 2017-01-01 00:00:00 UTC, the builtin table's last change: the raw clock's zero.
constexpr std::int64_t epoch_unix = 1483228800;

ntp::adjustment step(double by) {
  return {.what = ntp::adjustment::kind::stepped, .step = by, .frequency = 0.0};
}
} // namespace

TEST_CASE("wall clock: no time before the first adjustment; a step sets it") {
  raw_clock raw{.ns = 5 * s};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  CHECK(!clock.now().has_value());
  CHECK(!clock.unix_time().has_value());
  // Before any step the disciplined clock reads the epoch plus the raw time, as TAI.
  CHECK_EQ(clock.tai_now().seconds(), epoch_unix + 37 + 5);
  // Held and refused adjustments change nothing.
  clock.adjust({.what = ntp::adjustment::kind::held, .step = 9.0, .frequency = 0.0}, 0.0, 2, 0);
  clock.adjust({.what = ntp::adjustment::kind::refused, .step = 9.0, .frequency = 0.0}, 0.0, 2, 0);
  CHECK(!clock.now().has_value());
  // A step of 1000 s, from no time, leaving 0.0004 s: the offset is what is left, not the
  // step, which no clock was off by (decision 0108 amendment A5).
  clock.adjust(step(1000.0), 0.0004, 2, 0);
  const auto t = clock.now();
  REQUIRE(t.has_value());
  CHECK_EQ(t->unix_ns, (epoch_unix + 5 + 1000) * s);
  CHECK_EQ(t->offset, 0.0004);
  CHECK_EQ(t->since_sync, 0.0);
  CHECK_EQ(t->stratum, 2);
  CHECK_EQ(t->leap, 0);
  CHECK(clock.unix_time() == std::optional<std::int64_t>(epoch_unix + 5 + 1000));
  // 2.5 s later.
  raw.ns += 5 * s / 2;
  const auto later = clock.now();
  REQUIRE(later.has_value());
  CHECK_EQ(later->unix_ns, (epoch_unix + 1005) * s + 5 * s / 2);
  CHECK_EQ(later->since_sync, 2.5);
  CHECK(clock.unix_time() == std::optional<std::int64_t>(epoch_unix + 1007));
}

TEST_CASE("wall clock: a slew changes the rate from then on and records the offset given") {
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  clock.adjust(step(0.0), 0.0, 1, 0);
  raw.ns = 100 * s;
  // 100 ppm fast from now on.
  clock.adjust({.what = ntp::adjustment::kind::slewed, .step = 0.0, .frequency = 1e-4}, 0.003, 3,
               1);
  raw.ns = 1100 * s;
  const auto t = clock.now();
  REQUIRE(t.has_value());
  // 1100 s plus 100 ppm of the 1000 s since the slew: 0.1 s.
  const std::int64_t expect = (epoch_unix + 1100) * s + s / 10;
  CHECK(t->unix_ns - expect < 1000 && expect - t->unix_ns < 1000);
  CHECK_EQ(t->offset, 0.003);
  CHECK_EQ(t->stratum, 3);
  CHECK_EQ(t->leap, 1);
  CHECK_EQ(t->since_sync, 1000.0);
}

TEST_CASE("wall clock: a step's time is synchronized; past the holdover it runs on as such") {
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 60);
  clock.adjust(step(10.0), -0.0002, 2, 0);
  raw.ns = 60 * s;
  REQUIRE(clock.now().has_value());
  CHECK(clock.now()->quality == web::time_quality::synchronized);
  // One nanosecond past the holdover: the same clock, its time still given and still the
  // Date source, with the last adjustment's record.
  raw.ns = 60 * s + 1;
  const auto late = clock.now();
  REQUIRE(late.has_value());
  CHECK(late->quality == web::time_quality::past_holdover);
  CHECK_EQ(late->since_sync, 60.000000001);
  CHECK_EQ(late->unix_ns / s, epoch_unix + 70);
  CHECK_EQ(late->offset, -0.0002);
  CHECK_EQ(late->stratum, 2);
  CHECK(clock.unix_time() == std::optional<std::int64_t>(epoch_unix + 70));
  // An adjustment makes it synchronized again.
  clock.adjust(step(0.0), 0.0, 2, 0);
  REQUIRE(clock.now().has_value());
  CHECK(clock.now()->quality == web::time_quality::synchronized);
}

TEST_CASE("wall clock: a seed gives the RTC's time, not synchronized, until a step") {
  raw_clock raw{.ns = 3 * s};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  // The RTC's reading (a December morning, as Unix seconds), 3 s after the raw clock's zero.
  constexpr std::int64_t rtc = 1797330030;
  CHECK(clock.seed(rtc));
  CHECK_EQ(clock.tai_now().seconds(), rtc + 37);
  const auto from_rtc = clock.now();
  REQUIRE(from_rtc.has_value());
  CHECK(from_rtc->quality == web::time_quality::rtc);
  CHECK_EQ(from_rtc->unix_ns, rtc * s);
  // Nothing claimed: no offset, age or stratum, the leap indicator unsynchronized.
  CHECK_EQ(from_rtc->offset, 0.0);
  CHECK_EQ(from_rtc->since_sync, 0.0);
  CHECK_EQ(from_rtc->stratum, 16);
  CHECK_EQ(from_rtc->leap, 3);
  // Not the Date source: nothing checked the RTC.
  CHECK(!clock.unix_time().has_value());
  // The raw clock runs on from the seed, and the RTC's time with it.
  raw.ns += 2 * s;
  CHECK_EQ(clock.tai_now().seconds(), rtc + 37 + 2);
  CHECK_EQ(clock.now()->unix_ns, (rtc + 2) * s);
  // However long: the RTC's time has no holdover.
  raw.ns += 100'000 * s;
  CHECK(clock.now()->quality == web::time_quality::rtc);
  raw.ns -= 100'000 * s;
  // The first step corrects the RTC's error, 0.25 s, and the time is NTP's; its offset is
  // what the step left, not the RTC's error.
  clock.adjust(step(0.25), 0.0001, 2, 0);
  const auto t = clock.now();
  REQUIRE(t.has_value());
  CHECK(t->quality == web::time_quality::synchronized);
  CHECK_EQ(t->unix_ns, (rtc + 2) * s + s / 4);
  CHECK_EQ(t->offset, 0.0001);
  CHECK_EQ(t->stratum, 2);
  CHECK(clock.unix_time() == std::optional<std::int64_t>(rtc + 2));
  // After an adjustment a seed changes nothing.
  CHECK(!clock.seed(rtc + 1000));
  CHECK_EQ(clock.now()->unix_ns, (rtc + 2) * s + s / 4);
}

TEST_CASE("wall clock: a slew as the first adjustment after a seed makes the time NTP's") {
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  CHECK(clock.seed(1797330030));
  // Held and refused adjustments leave the RTC's time as it is.
  clock.adjust({.what = ntp::adjustment::kind::held, .step = 9.0, .frequency = 0.0}, 0.0, 2, 0);
  clock.adjust({.what = ntp::adjustment::kind::refused, .step = 9.0, .frequency = 0.0}, 0.0, 2, 0);
  CHECK(clock.now()->quality == web::time_quality::rtc);
  clock.adjust({.what = ntp::adjustment::kind::slewed, .step = 0.0, .frequency = 0.0}, 0.002, 3, 0);
  CHECK(clock.now()->quality == web::time_quality::synchronized);
  CHECK_EQ(clock.now()->offset, 0.002);
}

TEST_CASE("wall clock: a refused seed leaves no time") {
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  CHECK(!clock.seed(epoch_unix - 1));
  CHECK(!clock.now().has_value());
}

TEST_CASE("wall clock: a seed before the leap table's last change, or an era past it, is refused") {
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  CHECK(!clock.seed(epoch_unix - 1));                       // the RTC's battery ran out: 2000-01-01
  CHECK(!clock.seed(epoch_unix + (std::int64_t{1} << 31))); // NTP's era would be misread
  CHECK_EQ(clock.tai_now().seconds(), epoch_unix + 37);     // unchanged
  CHECK(clock.seed(epoch_unix));
  CHECK(clock.seed(epoch_unix + (std::int64_t{1} << 31) - 1));
  CHECK_EQ(clock.tai_now().seconds(), epoch_unix + (std::int64_t{1} << 31) - 1 + 37);
}

namespace {
struct service {
  std::uint32_t poll = 0;
  static void status(const void* ctx, web::time_status& out) noexcept {
    out.name = "pool.example";
    out.wanted = 4;
    out.source_count = 1;
    out.sources[0].state.state = ntp::source_state::selected;
    out.system.stratum = static_cast<const service*>(ctx)->poll == 0 ? 9 : 3;
  }
  static std::uint32_t next_poll(const void* ctx) noexcept {
    return static_cast<const service*>(ctx)->poll;
  }
};
const web::wall_clock::service_hooks hooks{&service::status, &service::next_poll};

std::string_view hello() { return "hi"; }
using api = web::routes<web::get<"/", hello>>;
} // namespace

TEST_CASE("wall clock: the service's status and next poll, at least 1 s") {
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  // Before the host sets its hooks: an empty status, a retry after 1 s.
  CHECK(clock.status().name == nullptr);
  CHECK_EQ(clock.next_poll_s(), 1u);
  service svc;
  clock.set_service(&hooks, &svc);
  const auto st = clock.status();
  CHECK(std::string_view(st.name) == "pool.example");
  CHECK_EQ(st.wanted, 4u);
  CHECK_EQ(st.source_count, 1u);
  CHECK_EQ(st.system.stratum, 9);
  CHECK(!st.now.has_value());
  CHECK_EQ(clock.next_poll_s(), 1u); // the service says 0
  svc.poll = 64;
  CHECK_EQ(clock.next_poll_s(), 64u);
  clock.adjust(step(0.0), 0.0, 2, 0);
  CHECK(clock.status().now.has_value());
}

TEST_CASE("wall clock: a router over it has its time as the Date source, empty until set") {
  CHECK(web::date_source<web::wall_clock>);
  raw_clock raw{};
  web::wall_clock clock(&raw_clock::read, &raw, leaps, 86400);
  const web::router<api, web::wall_clock> r(clock);
  CHECK(!r.unix_time().has_value());
  CHECK(clock.seed(epoch_unix + 5));
  CHECK(!r.unix_time().has_value()); // the RTC's time: no Date
  clock.adjust(step(0.0), 0.0, 2, 0);
  CHECK(r.unix_time() == std::optional<std::int64_t>(epoch_unix + 5));
}
