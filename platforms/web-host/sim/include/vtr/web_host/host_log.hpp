// The simulated host's part for web::event_log (decision 0108 item 25), which
// <vtr/web/log.hpp> includes: the host's events (<vtr/web_host/event_log.hpp>) in a
// recording sink of sim_host::log_records records, which the environment's `log` shows to
// the twin test, stamped by the environment's executor's clock and drained by a task on
// it. The part is the program's DNS and TLS hook while it lives (the environment that owns
// it destroys it after the test).
#pragma once

#include <vtr/log/drain.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/event_log.hpp>

namespace vtr::web::sim_host {

// The event-log part of the set over `Context` (<vtr/web/app.hpp>).
template <log::level Min, class Context>
class option_part<event_log_at<Min>, Context> {
public:
  using recording_type = log::recording_sink<log_records>;
  using sinks_type = log::sinks<recording_type>;
  using events_type = web_host::host_events<event_log_at<Min>, sinks_type>;

  explicit option_part(const Context& context) noexcept
      : ex_(context.env.ex),
        events_(time::clock_ref(*context.env.ex), sinks_type(recording_type{})) {
    events_.hook();
    context.env.log = &events_.logger().sinks().template get<0>();
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The drain, until `stop`.
  vtr::task<void> run(io::cancel_token stop) { return log::drain(events_.logger(), *ex_, stop); }

  [[nodiscard]] events_type& events() noexcept { return events_; }

private:
  exec::executor* ex_;
  events_type events_;
};

} // namespace vtr::web::sim_host
