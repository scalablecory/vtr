// The Linux host's part for web::event_log (decision 0108 items 23 and 25), which
// <vtr/web/log.hpp> includes: the host's events (<vtr/web_host/event_log.hpp>) on stderr
// through log's console sink (hal/linux/log-linux): coloured when stderr is a terminal and
// NO_COLOR is unset or empty, plain otherwise, the uptime counted from the start of the
// run (UTC once web::ntp has set its clock). The drain runs on the run's executor until the
// stop; then flush writes what is left. The drain shares its core with the server, so
// stderr is written through `fd_out::never_blocking`: a reader that stalls (a pipe nobody
// reads, a terminal paused with Ctrl-S) costs dropped lines, counted and noted in the log
// when it reads again, never the server's progress; main ignores SIGPIPE, so a reader
// that goes costs the same. run_with points the NTP part's, the HTTPS server's and the
// fetcher's reports at its events.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/log/drain.hpp>
#include <vtr/log/linux.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/web_host/log_feed_sink.hpp>

namespace vtr::web::linux_host {

// The event log of `Option` (an event_log_at) on stderr; with web::live_log (`Live`) also
// into the live log's feed (<vtr/web_host/log_feed_sink.hpp>), which the run shows on the
// host view.
template <class Option, bool Live>
class log_part {
public:
  using console_type = log::console_sink<log::linux_stderr::fd_out>;
  using feed_sinks = web_host::feed_sinks<Live, false, console_type>;
  using sinks_type = typename feed_sinks::type;
  using events_type = web_host::host_events<Option, sinks_type>;

  // `clock` and `ex` must outlive the part; `records` is web::live_log's (unread without).
  // Throws: `out_of_space` with web::live_log, when the page heap has no room for its ring.
  log_part(time::clock_ref clock, exec::executor& ex, std::uint32_t records) noexcept(!Live)
      : feed_(ex, records), events_(clock, make_sinks(feed_, clock.now())) {}
  log_part(const log_part&) = delete;
  log_part& operator=(const log_part&) = delete;

  // Spawns the drain on `ex` until `stop`.
  void start(exec::executor& ex, io::cancel_token stop) {
    ex.spawn(log::drain(events_.logger(), ex, stop));
  }
  // Writes what the rings still hold (after the drain ended).
  void flush() noexcept {
    while (events_.logger().drain_some(log::drain_batch) != 0) {
    }
  }
  [[nodiscard]] events_type* events() noexcept { return &events_; }
  // With web::live_log: the feed.
  [[nodiscard]] web::log_feed& feed() noexcept
    requires Live
  {
    return feed_;
  }

private:
  // The console on stderr, its uptime from `start`, and the feed's sink with web::live_log.
  static sinks_type make_sinks(typename feed_sinks::feed_type& feed, time::instant start) {
    const log::console_options options = log::linux_stderr::stderr_options(start);
    return feed_sinks::make(feed, options.uptime_origin,
                            console_type(log::linux_stderr::fd_out::never_blocking(), options));
  }

  [[no_unique_address]] typename feed_sinks::feed_type feed_; // before the sinks that write it
  events_type events_;
};

} // namespace vtr::web::linux_host
