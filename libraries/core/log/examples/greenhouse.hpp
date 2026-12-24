// What the greenhouse examples share: its categories, its settings, and what it logs.
#pragma once

#include <cstddef>
#include <cstdio>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>

struct screen {
  void write(std::string_view text) noexcept { std::fwrite(text.data(), 1, text.size(), stdout); }
};
using console = vtr::log::console_sink<screen>;

// guide: settings
// The greenhouse's own names for where an event comes from, up to 7 letters each. The
// second value is the name, the third a colour.
inline constexpr vtr::log::category heating{vtr::log::cat::app_first, "heat", 9};
inline constexpr vtr::log::category watering{vtr::log::cat::app_first + 1, "water", 12};
inline constexpr vtr::log::category door{vtr::log::cat::app_first + 2, "door", 8};

struct settings : vtr::log::config {
  static constexpr vtr::log::level min_level = vtr::log::level::debug; // the default is info
  static constexpr std::size_t ring_records = 16;                      // the default is 64
  template <vtr::log::category C>
  static constexpr bool enabled = C.id != door.id; // it opens all day long: leave it out
};
// guide: end

// guide: check
// Looks at one temperature. The logger is a template argument, so that a test can bring
// its own.
void check_temperature(auto& events, double degrees) {
  events.template debug<heating, "{degrees} degrees">(degrees);
  if (degrees < 5)
    events.template warning<heating, "frost at {degrees} degrees, heating on">(degrees);
}
// guide: end
