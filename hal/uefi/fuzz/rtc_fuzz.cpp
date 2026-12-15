// Fuzzes unix_seconds with any EFI_TIME the firmware's GetTime may write. The input is
// text, up to nine decimal numbers separated by anything else, so seeds stay readable:
// year, month, day, hour, minute, second, nanosecond, time zone (as its 16 bits) and
// daylight, each truncated to its field's width (missing numbers are 0; digits past 20
// wrap). A time it accepts must have every field in range and round-trip through the civil
// calendar to the same date and time of day.
#include <cstdint>
#include <cstdlib>
#include <vtr/timebase/instant.hpp>
#include <vtr/uefi/rtc.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::uint64_t v[9] = {};
  std::size_t n = 0;
  bool in_number = false;
  for (std::size_t i = 0; i < size && n < 9; ++i) {
    const std::uint8_t c = data[i];
    if (c < '0' || c > '9') {
      n += in_number ? 1 : 0;
      in_number = false;
      continue;
    }
    v[n] = v[n] * 10 + (c - '0');
    in_number = true;
  }
  vtr::uefi::time t{};
  t.year = static_cast<std::uint16_t>(v[0]);
  t.month = static_cast<std::uint8_t>(v[1]);
  t.day = static_cast<std::uint8_t>(v[2]);
  t.hour = static_cast<std::uint8_t>(v[3]);
  t.minute = static_cast<std::uint8_t>(v[4]);
  t.second = static_cast<std::uint8_t>(v[5]);
  t.nanosecond = static_cast<std::uint32_t>(v[6]);
  t.time_zone = static_cast<std::int16_t>(static_cast<std::uint16_t>(v[7]));
  t.daylight = static_cast<std::uint8_t>(v[8]);
  const auto s = vtr::uefi::unix_seconds(t);
  if (!s)
    return 0;
  const std::int64_t days = *s >= 0 ? *s / 86400 : -((-*s + 86399) / 86400);
  const std::int64_t of_day = *s - days * 86400;
  const auto d = vtr::timebase::civil_from_days(days);
  if (d.year != t.year || d.month != t.month || d.day != t.day || of_day / 3600 != t.hour ||
      of_day / 60 % 60 != t.minute || of_day % 60 != t.second || t.nanosecond > 999'999'999)
    std::abort();
  return 0;
}
