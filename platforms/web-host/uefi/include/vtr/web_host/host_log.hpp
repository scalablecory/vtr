// The UEFI host's part for web::event_log (decision 0108 items 23 to 26 and 28), which
// <vtr/web/log.hpp> includes: the host's events (<vtr/web_host/event_log.hpp>) on the serial
// console, coloured with ANSI SGR (log's console sink, the uptime since power-on), and on
// the display when the firmware gave one: the GOP framebuffer the platform found
// (platform::display(), linked by vtr_app's DISPLAY: the image's vtr::platform-display), a
// text grid over it in cells from platform::memory(), and text_grid::log_sink, painted by
// its task at most once per text_grid::paint_interval, with the status line
// (web_host::format_status: the address, IPv4 or without one, with web::ipv6, the global
// IPv6 one; the uptime, UTC once web::ntp's clock is set; the requests served, the last NTP
// adjustment) refreshed every second. Both sinks print each line's time as UTC once the
// clock is set (host_events::ntp_wall_time), the uptime since power-on before. Without a display
// (none, PixelBltOnly, or an image without the display's entry) the console alone is used, with no
// error; the console says which: `display: WxH, ...` or `display: none (why)`.
//
// The part is the set's address and link watcher (the lease and the carrier, logged); the
// set points the other parts' reports (DNS, NTP, TLS, mDNS) at its events, and serves its
// handler through web_host::logged_handler over them. Built once, on the boot core, before
// anything is served.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/log/console.hpp>
#include <vtr/log/drain.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/text_grid/log_sink.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// The display's sink in the image's fan-out: the grid's log sink, or nothing without one.
struct display_out {
  text_grid::log_sink* sink = nullptr; // null: no display
  void write(const log::record& rec) noexcept {
    if (sink != nullptr)
      sink->write(rec);
  }
  // Lines show UTC from now on (host_events::ntp_wall_time).
  void set_utc_offset(time::duration utc_minus_monotonic) noexcept {
    if (sink != nullptr)
      sink->set_utc_offset(utc_minus_monotonic);
  }
};

// The event-log part of the set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <log::level Min, class Context>
class option_part<event_log_at<Min>, Context> {
public:
  using console_type = log::console_sink<platform::serial_console>;
  using sinks_type = log::sinks<console_type, display_out>;
  using events_type = web_host::host_events<event_log_at<Min>, sinks_type>;

  explicit option_part(const Context& context) noexcept
      : running_(&context.running),
        events_(detail::stack_clock(),
                sinks_type(console_type(platform::serial_console{},
                                        {.colors = true, .uptime_origin = time::instant{}}),
                           display_out{open_display()})) {}
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The drain until `stop`; with a display, its paint task beside it.
  vtr::task<void> run(io::cancel_token stop) {
    if (sink_)
      running_->ex.spawn(text_grid::paint(*sink_, running_->ex, *this, stop));
    return log::drain(events_.logger(), running_->ex, stop);
  }

  // The host's hooks: a lease bound or given up, a carrier change.
  void address_changed() noexcept {
    const io::ipv4_address address = running_->stack.interface().address;
    if (address == io::ipv4_address{})
      events_.address_lost();
    else
      events_.address(address, running_->host.dns_server());
  }
  void link_changed(bool up) noexcept { events_.link(up); }

  // With web::ipv6: the IPv6 part's view, whose global address the status line shows when
  // there is no IPv4 one (the set, once every part is built).
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires Context::template
  has<ipv6> {
    view_ = &view;
  }

  // The paint task's status source (text_grid::status_source).
  void refresh(text_grid::log_sink& sink, time::instant now) noexcept {
    char text[128];
    io::ipv6_address v6{};
    if constexpr (Context::template has<ipv6>)
      if (view_ != nullptr)
        v6 = view_->global();
    sink.status(web_host::format_status(text, running_->stack.interface().address,
                                        now - time::instant{}, events_.requests(),
                                        events_.ntp_status(now), v6));
  }

  [[nodiscard]] events_type& events() noexcept { return events_; }

private:
  // The display's grid and sink over the firmware's framebuffer, or null (the console says
  // which). Called once, while the part is built.
  text_grid::log_sink* open_display() noexcept {
    const auto view = platform::display();
    if (!view) {
      platform::print("display: none (%s)\n", uefi::describe(view.error()));
      return nullptr;
    }
    const std::size_t cells = text_grid::cells_needed(*view);
    auto memory =
        platform::memory().allocate(cells * sizeof(text_grid::cell), alignof(text_grid::cell));
    if (cells == 0 || !memory) {
      platform::print("display: %ux%u, no grid (too small, or no memory for its cells)\n",
                      view->width, view->height);
      return nullptr;
    }
    // Cannot throw: the view is valid and holds a grid (cells != 0), and the storage is
    // cells_needed's.
    grid_.emplace(*view, std::span<text_grid::cell>(
                             reinterpret_cast<text_grid::cell*>(memory->data()), cells));
    const text_grid::grid_layout& at = grid_->layout();
    platform::print("display: %ux%u, %u columns, %u rows, scale %u\n", view->width, view->height,
                    at.columns, at.rows, at.scale);
    sink_.emplace(*grid_, text_grid::log_sink_options{.uptime_origin = time::instant{}});
    return &*sink_;
  }

  nic_machine<typename Context::nic_type>* running_;
  std::optional<text_grid::grid> grid_;     // the display's grid; open_display sets it
  std::optional<text_grid::log_sink> sink_; // its log sink; likewise
  events_type events_;                      // after the sink, which it writes to
  struct no_view {};
  // With web::ipv6: the IPv6 part's view, set by use_ipv6.
  [[no_unique_address]] std::conditional_t<Context::template has<ipv6>, const web_host::ipv6_view*,
                                           no_view> view_{};
};

} // namespace vtr::web::uefi_host
