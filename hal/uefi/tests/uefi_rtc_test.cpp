// Host tests of the real-time clock's firmware side (rtc.hpp): EFI_TIME as Unix seconds,
// each field's range refused, and GetTime's statuses against a scripted runtime table.
#include <cstdint>
#include <vtr/testing/testing.hpp>
#include <vtr/uefi/rtc.hpp>

using namespace vtr;
using namespace vtr::uefi;

namespace {
constexpr time at(std::uint16_t y, std::uint8_t mo, std::uint8_t d, std::uint8_t h = 0,
                  std::uint8_t mi = 0, std::uint8_t s = 0) {
  time t;
  t.year = y;
  t.month = mo;
  t.day = d;
  t.hour = h;
  t.minute = mi;
  t.second = s;
  t.time_zone = unspecified_time_zone;
  return t;
}

// The scripted GetTime: the time it gives and the status it returns.
time given{};
status answer = success;
bool asked_capabilities = false;
status VTR_EFIAPI fake_get_time(time* out, void* capabilities) {
  asked_capabilities = capabilities != nullptr;
  *out = given;
  return answer;
}
runtime_services table_with_get_time() {
  runtime_services rt{};
  rt.fn[get_time_i] = reinterpret_cast<void*>(&fake_get_time);
  return rt;
}
} // namespace

TEST_CASE("uefi rtc: a time is Unix seconds, the zone, daylight and nanoseconds ignored") {
  CHECK(unix_seconds(at(1970, 1, 1)) == std::expected<std::int64_t, rtc_absent>(0));
  CHECK(unix_seconds(at(2026, 12, 15, 10, 20, 30)) ==
        std::expected<std::int64_t, rtc_absent>(1797330030));
  // Before 1970 (UEFI allows 1900): negative.
  CHECK(unix_seconds(at(1900, 1, 1)) == std::expected<std::int64_t, rtc_absent>(-2208988800));
  CHECK(unix_seconds(at(9999, 12, 31, 23, 59, 59)) ==
        std::expected<std::int64_t, rtc_absent>(253402300799));
  time zoned = at(2026, 12, 15, 10, 20, 30);
  zoned.time_zone = 60;
  zoned.daylight = 1;
  zoned.nanosecond = 999'999'999;
  CHECK(unix_seconds(zoned) == std::expected<std::int64_t, rtc_absent>(1797330030));
}

TEST_CASE("uefi rtc: each field past its range is invalid_time") {
  const auto bad =
      std::expected<std::int64_t, rtc_absent>(std::unexpected(rtc_absent::invalid_time));
  CHECK(unix_seconds(time{}) == bad); // a clock never set: all zeros
  CHECK(unix_seconds(at(1899, 12, 31)) == bad);
  CHECK(unix_seconds(at(10000, 1, 1)) == bad);
  CHECK(unix_seconds(at(2026, 0, 1)) == bad);
  CHECK(unix_seconds(at(2026, 13, 1)) == bad);
  CHECK(unix_seconds(at(2026, 1, 0)) == bad);
  CHECK(unix_seconds(at(2026, 4, 31)) == bad);
  CHECK(unix_seconds(at(2026, 12, 32)) == bad);
  CHECK(unix_seconds(at(2026, 2, 29)) == bad); // not a leap year
  CHECK(unix_seconds(at(2028, 2, 29)).has_value());
  CHECK(unix_seconds(at(2026, 12, 31)).has_value());
  CHECK(unix_seconds(at(2026, 1, 1, 24)) == bad);
  CHECK(unix_seconds(at(2026, 1, 1, 0, 60)) == bad);
  CHECK(unix_seconds(at(2026, 1, 1, 0, 0, 60)) == bad);
  time late = at(2026, 1, 1);
  late.nanosecond = 1'000'000'000;
  CHECK(unix_seconds(late) == bad);
}

TEST_CASE("uefi rtc: GetTime's time, EFI_UNSUPPORTED as no clock, another error as a failure") {
  runtime_services rt = table_with_get_time();
  given = at(2026, 12, 15, 10, 20, 30);
  answer = success;
  CHECK(read_rtc(rt) == std::expected<std::int64_t, rtc_absent>(1797330030));
  CHECK(!asked_capabilities);
  answer = unsupported;
  CHECK(read_rtc(rt) ==
        std::expected<std::int64_t, rtc_absent>(std::unexpected(rtc_absent::no_clock)));
  answer = error_bit | 7; // EFI_DEVICE_ERROR
  CHECK(read_rtc(rt) ==
        std::expected<std::int64_t, rtc_absent>(std::unexpected(rtc_absent::device_error)));
  // Success with a time that is not one.
  answer = success;
  given = time{};
  CHECK(read_rtc(rt) ==
        std::expected<std::int64_t, rtc_absent>(std::unexpected(rtc_absent::invalid_time)));
}

TEST_CASE("uefi rtc: each reason has its own description") {
  CHECK(describe(rtc_absent::no_clock) == "no real-time clock");
  CHECK(describe(rtc_absent::device_error) == "the real-time clock failed");
  CHECK(describe(rtc_absent::invalid_time) == "the real-time clock's time is not a date");
}
