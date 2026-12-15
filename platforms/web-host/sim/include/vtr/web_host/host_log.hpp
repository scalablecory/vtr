// The simulated host's part for web::event_log (decision 0108 item 25), which
// <vtr/web/log.hpp> includes: the host's events (<vtr/web_host/event_log.hpp>) in a
// recording sink of sim_host::log_records records, which the environment's `log` shows to
// the twin test, stamped by the environment's executor's clock and drained by a task on
// it. The set points its other parts' reports at these events (<vtr/web/app.hpp>), and the
// environment's `status_line` gives the line a display would show (web_host::format_status:
// the stack's address, the executor's time as the uptime, the requests, the NTP state).
#pragma once

#include <span>
#include <string_view>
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
      : env_(&context.env),
        events_(time::clock_ref(*context.env.ex), sinks_type(recording_type{})) {
    context.env.log = &events_.logger().sinks().template get<0>();
    context.env.status_line = &status_of;
    context.env.status_part = this;
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The drain, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    return log::drain(events_.logger(), *env_->ex, stop);
  }

  [[nodiscard]] events_type& events() noexcept { return events_; }

private:
  static std::string_view status_of(const void* part, std::span<char> out) noexcept {
    const auto* self = static_cast<const option_part*>(part);
    const time::instant now = self->env_->ex->now();
    return web_host::format_status(out, self->env_->stack->interface().address,
                                   now - time::instant{}, self->events_.requests(),
                                   self->events_.ntp_status(now));
  }

  environment* env_;
  events_type events_;
};

} // namespace vtr::web::sim_host
