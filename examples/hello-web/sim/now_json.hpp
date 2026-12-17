// /now's body as the twins read it: hello.cpp answers a web::time_reading as JSON
// (vtr/web/time_json.hpp), read back here into the same type, with its time as Unix
// milliseconds.
#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/web/time_json.hpp>

namespace hello_twin {

// `body` read as a time_reading, or nullopt when it is not one. Its strings borrow `body`.
inline std::optional<vtr::web::time_reading> reading_of(const std::string& body) {
  // /now's strings have no escapes: nothing is decoded, so an arena with no room will do.
  vtr::alloc::arena no_store(std::span<std::byte>{});
  auto got = vtr::json::read<vtr::web::time_reading>(std::string_view(body), no_store);
  if (!got.has_value())
    return std::nullopt;
  return *got;
}

// A reading's time ("2026-12-15T10:20:30.123Z") as Unix milliseconds; -1 when it is not one.
inline std::int64_t unix_ms_of(const vtr::web::time_reading& reading) {
  const std::string text(reading.time.data(), reading.time.size());
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, ms = 0;
  if (text.size() != vtr::web::time_reading::time_max ||
      std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d.%3dZ", &year, &month, &day, &hour, &minute,
                  &second, &ms) != 7)
    return -1;
  const std::int64_t days = vtr::timebase::days_from_civil(year, static_cast<unsigned>(month),
                                                           static_cast<unsigned>(day));
  return ((days * 24 + hour) * 60 + minute) * 60'000 + second * 1000 + ms;
}

// /now's body as Unix milliseconds; -1 when it is not a reading.
inline std::int64_t unix_ms_of(const std::string& body) {
  const auto reading = reading_of(body);
  return reading.has_value() ? unix_ms_of(*reading) : -1;
}

// Where /now's body says its time comes from: "rtc", "synchronized" or "past_holdover",
// with " stratum N" when it has one ("synchronized stratum 2"); empty when it is not a
// reading.
inline std::string quality_of(const std::string& body) {
  const auto reading = reading_of(body);
  if (!reading.has_value())
    return {};
  std::string out(reading->quality);
  if (reading->stratum.has_value())
    out += " stratum " + std::to_string(*reading->stratum);
  return out;
}

} // namespace hello_twin
