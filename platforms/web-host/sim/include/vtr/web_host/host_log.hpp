// The simulated host's part for web::event_log (decision 0108 item 25), which
// <vtr/web/log.hpp> includes: the host's events (<vtr/web_host/event_log.hpp>) in a
// recording sink of sim_host::log_records records, which the environment's `log` shows to
// the twin test, stamped by the environment's executor's clock and drained by a task on
// it. The set points its other parts' reports at these events (<vtr/web/app.hpp>), and the
// environment's `status_line` gives the line a display would show (web_host::format_status:
// the stack's address, or with web::ipv6 and none the global IPv6 one, the executor's time
// as the uptime, the requests, the NTP state, on a display as wide as the caller's buffer).
#pragma once

#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/log/drain.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/log_feed_sink.hpp>
#include <vtr/web_host/ntp_option.hpp>

namespace vtr::web::sim_host {

// The recording sink, also keeping the ring's peak: the most records waiting in the ring
// when the drain wrote one. A record is written before it leaves the ring, so every count
// the ring reached is seen. `watch` names the logger's ring once the logger holds the sink;
// before, it keeps no peak.
class peak_recording : public log::recording_sink<log_records> {
public:
  void write(const log::record& rec) noexcept {
    if (room_ != nullptr) {
      const std::size_t waiting = ring_records_ - room_(logger_);
      peak_ = waiting > peak_ ? waiting : peak_;
    }
    recording_sink::write(rec);
  }
  // From now on, the peak of `logger`'s ring of `ring_records`, whose room `room` gives.
  // `logger` must outlive this sink (it holds it).
  void watch(const void* logger, std::size_t (*room)(const void*) noexcept,
             std::size_t ring_records) noexcept {
    logger_ = logger;
    room_ = room;
    ring_records_ = ring_records;
  }
  [[nodiscard]] const std::size_t& peak() const noexcept { return peak_; }

private:
  const void* logger_ = nullptr;                        // set by watch
  std::size_t (*room_)(const void*) noexcept = nullptr; // set by watch
  std::size_t ring_records_ = 0;                        // set by watch
  std::size_t peak_ = 0; // the most records waiting at a write; write raises it
};

// The event-log part of the set over `Context` (<vtr/web/app.hpp>).
// With web::ntp the clock may give the environment RTC's time first (host_ntp.hpp), which
// the events and the status line mark (`rtc`), as on the UEFI hosts.
template <log::level Min, std::size_t Slots, class Context>
class option_part<event_log_at<Min, Slots>, Context> {
  static constexpr bool rtc = Context::template has<ntp>;
  // With web::live_log: the feed, and its sink after the recording.
  static constexpr bool live = Context::template has<live_log>;

public:
  using recording_type = peak_recording;
  using feed_sinks = web_host::feed_sinks<live, rtc, recording_type>;
  using sinks_type = typename feed_sinks::type;
  using events_type = web_host::host_events<event_log_at<Min, Slots>, sinks_type, rtc>;

  // Throws: `out_of_space` with web::live_log, when the page heap has no room for its ring.
  explicit option_part(const Context& context) noexcept(!live)
      : env_(&context.env), feed_(*context.env.ex, live_records(context)),
        events_(time::clock_ref(*context.env.ex),
                feed_sinks::make(feed_, time::instant{}, recording_type{})) {
    auto& recording = events_.logger().sinks().template get<0>();
    recording.watch(&events_.logger(), &room_of,
                    events_type::logger_type::config_type::ring_records);
    context.env.log = &recording;
    context.env.log_peak = &recording.peak();
    context.env.log_dropped = &dropped_of;
    context.env.log_part = this;
    if constexpr (live)
      context.env.live_log = &feed_;
    context.env.status_line = &status_of;
    context.env.status_part = this;
    if constexpr (Slots > 0) {
      context.env.set_level = &level_of;
      context.env.level_part = this;
    }
    if constexpr (rtc)
      holdover_ = time::seconds(context.template option<ntp>().holdover_s);
    events_.start_levels(context.template option<event_log_at<Min, Slots>>());
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The drain, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    // The request ends held until their responses are acknowledged (delivery.hpp).
    env_->ex->spawn(events_.deliveries().run(*env_->ex, stop));
    return log::drain(events_.logger(), *env_->ex, stop);
  }

  [[nodiscard]] events_type& events() noexcept { return events_; }
  // With web::live_log: the feed the application's view shows (the set, once it is built).
  [[nodiscard]] web::log_feed& feed() noexcept
    requires live
  {
    return feed_;
  }

  // With web::ipv6: the IPv6 part's view, whose global address the status line shows when
  // there is no IPv4 one (the set, once every part is built).
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires Context::template
  has<ipv6> {
    view_ = &view;
  }

private:
  // The recording's view of the ring, and the environment's log_dropped.
  static std::size_t room_of(const void* logger) noexcept {
    return static_cast<const typename events_type::logger_type*>(logger)->room();
  }
  static std::uint64_t dropped_of(void* part) noexcept {
    return static_cast<option_part*>(part)->events_.logger().stats().dropped;
  }
  // The environment's set_level (Slots above 0).
  static bool level_of(void* part, const log::category& category, log::level at) noexcept {
    return static_cast<option_part*>(part)->events_.logger().set_level(category, at);
  }
  struct no_view {};
  static std::string_view status_of(const void* part, std::span<char> out) noexcept {
    const auto* self = static_cast<const option_part*>(part);
    const time::instant now = self->env_->ex->now();
    io::ipv6_address v6{};
    if constexpr (Context::template has<ipv6>)
      if (self->view_ != nullptr)
        v6 = self->view_->global();
    web_host::ntp_marks marks;
    if constexpr (rtc)
      marks = self->events_.ntp_marks_at(now, self->holdover_);
    // A display as wide as `out`.
    return web_host::format_status(out, self->env_->stack->interface().address,
                                   now - time::instant{}, self->events_.requests(),
                                   self->events_.ntp_status(now), v6, marks, out.size());
  }

  // The ring's lines with web::live_log (its option's), else none.
  static std::uint32_t live_records(const Context& context) noexcept {
    if constexpr (live)
      return context.template option<live_log>().records;
    else {
      (void)context;
      return 0;
    }
  }

  environment* env_;
  [[no_unique_address]] typename feed_sinks::feed_type feed_; // before the sinks that write it
  events_type events_;
  struct no_holdover {};
  // With web::ntp: its holdover, past which the status line says so; set at construction.
  [[no_unique_address]] std::conditional_t<rtc, time::duration, no_holdover> holdover_{};
  // With web::ipv6: the IPv6 part's view, set by use_ipv6.
  [[no_unique_address]] std::conditional_t<Context::template has<ipv6>, const web_host::ipv6_view*,
                                           no_view> view_{};
};

} // namespace vtr::web::sim_host
