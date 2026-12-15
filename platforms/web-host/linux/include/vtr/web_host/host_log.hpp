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
#include <vtr/log/drain.hpp>
#include <vtr/log/linux.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/event_log.hpp>

namespace vtr::web::linux_host {

// The event log of `Option` (an event_log_at) on stderr.
template <class Option>
class log_part {
public:
  using console_type = log::console_sink<log::linux_stderr::fd_out>;
  using sinks_type = log::sinks<console_type>;
  using events_type = web_host::host_events<Option, sinks_type>;

  // `clock` must outlive the part.
  explicit log_part(time::clock_ref clock) noexcept
      : events_(clock, sinks_type(console_type(log::linux_stderr::fd_out::never_blocking(),
                                               log::linux_stderr::stderr_options(clock.now())))) {}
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

private:
  events_type events_;
};

} // namespace vtr::web::linux_host
