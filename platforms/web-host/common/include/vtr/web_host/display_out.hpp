// The display's place in a host's sink fan-out (the UEFI host's host_log.hpp): a pointer to
// the display's log sink, null when the firmware gave no display, through which every record
// and every change of the lines' UTC offset goes on to that sink, the change's instant
// included (host_events::ntp_wall_time and ntp_rtc_time; log::line_clock: a line logged
// before the instant keeps the time it had when drawn later). Hosted, so a test reaches it
// (examples/hello-web/tests/display_out_test.cpp).
#pragma once

#include <vtr/log/record.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// The display's sink in a host's fan-out: the grid's log sink `Sink` (text_grid's log_sink,
// or with an RTC's time marked_log_sink), or nothing without one.
template <class Sink>
struct display_out {
  Sink* sink = nullptr; // null: no display; set once, when the host's part is built
  void write(const log::record& rec) noexcept {
    if (sink != nullptr)
      sink->write(rec);
  }
  // Lines logged from `since` on show UTC (host_events::ntp_wall_time).
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    if (sink != nullptr)
      sink->set_utc_offset(utc_minus_monotonic, since);
  }
  // Lines logged from `since` on show the RTC's UTC, marked (host_events::ntp_rtc_time).
  void set_approximate_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept
    requires requires(Sink& s) { s.set_approximate_utc_offset(utc_minus_monotonic, since); }
  {
    if (sink != nullptr)
      sink->set_approximate_utc_offset(utc_minus_monotonic, since);
  }
};

} // namespace vtr::web_host
