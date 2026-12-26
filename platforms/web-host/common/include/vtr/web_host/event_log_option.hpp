// The event log's option (decision 0108 items 24 and 25): `web::event_log`, or
// `web::event_log_at<level>` for another minimum level, or `web::event_log_levels` for
// run-time levels per category (decision 0244 item 6), and the logger configuration a host
// builds from it. event_log.hpp, which builds the host's logger (host_events), includes it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/log/logger.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

namespace detail {
// The categories' starting run-time levels of an event log with `Slots` of them, by id
// (0xff: not set, so the category starts at info, or at the compile-time minimum when that is
// higher); none without.
template <std::size_t Slots>
struct start_levels {
  std::array<std::uint8_t, Slots> at = [] {
    std::array<std::uint8_t, Slots> unset{};
    unset.fill(0xff);
    return unset;
  }();
};
template <>
struct start_levels<0> {};
} // namespace detail

// The option (a host_option, decision 0104): the host logs its events at `Min` and above.
// With `Slots` above 0 (event_log_levels), each category's threshold is also a run-time
// level (decision 0244 item 6): it starts where with() set it, else at info (`Min` when that
// is higher), so `Min` below info compiles in lines a run may turn on; and the host's
// logger changes it while it runs (host_events::logger().set_level). Categories with an id
// of `Slots` or more cannot be logged then (a compile error).
template <log::level Min, std::size_t Slots = 0>
struct event_log_at {
  static constexpr web_host::option_needs needs{};
  static constexpr bool logs_events = true; // how a host finds it among the options
  static constexpr log::level min_level = Min;
  static constexpr std::size_t level_slots = Slots;
  [[no_unique_address]] detail::start_levels<Slots> start{}; // set by with()
  // Records the UEFI host's serial console may fall behind the other sinks by before it
  // drops lines and says how many (its queue, web_host::console_queue, from the page heap):
  // at the default about a second of the 115,200-baud console's lines. From 1 to
  // max_console_records (valid()); a host without such a queue ignores it.
  std::uint32_t console_records = 64;
  // The most records whose bytes a size_t holds (above the field's range on 64 bits).
  static constexpr std::uint64_t max_console_records = SIZE_MAX / sizeof(log::record);

  // Whether a host can build what this asks for: console_records in its range.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return console_records >= 1 && std::uint64_t{console_records} <= max_console_records;
  }

  // This option with category `which` starting at `at` (below Min: Min, which the
  // compile-time filter keeps).
  [[nodiscard]] constexpr event_log_at with(const log::category& which,
                                            log::level at) const noexcept
    requires(Slots > 0)
  {
    event_log_at copy = *this;
    if (which.id < Slots)
      copy.start.at[which.id] = static_cast<std::uint8_t>(at < Min ? Min : at);
    return copy;
  }
};
// The event log at info and above: `web::run<Api>(state, web::event_log{})`.
using event_log = event_log_at<log::level::info>;
// The event log with run-time levels for the host's categories (log::cat's, ids below 16),
// down to debug: `web::event_log_levels{}.with(log::cat::ntp, log::level::warning)`; the
// others start at info.
using event_log_levels = event_log_at<log::level::debug, 16>;

} // namespace vtr::web

namespace vtr::web_host {

// The logger's configuration for an event_log_at<Min, Slots>: log's defaults with its level
// and its run-time level slots.
template <log::level Min, std::size_t Slots = 0>
struct event_config : log::config {
  static constexpr log::level min_level = Min;
  static constexpr std::size_t level_slots = Slots;
};

} // namespace vtr::web_host
