// The UEFI host's part for web::event_log (decision 0108 items 23 to 26 and 28), which
// <vtr/web/log.hpp> includes: the host's events (<vtr/web_host/event_log.hpp>) on the serial
// console, coloured with ANSI SGR (log's console sink, the uptime since power-on), and on
// the display when the firmware gave one: the GOP framebuffer the platform found
// (platform::display(), linked by vtr_app's DISPLAY: the image's vtr::platform-display), a
// text grid over it in cells from platform::memory(), and text_grid::log_sink, painted by
// its task at most once per text_grid::paint_interval, with the status line
// (web_host::format_status: the address, IPv4 or without one, with web::ipv6, the global
// IPv6 one; the uptime, UTC once web::ntp's clock is set; the requests served, the last NTP
// adjustment and its server, "past holdover" past it, a kiss since; the server and the kiss
// as the grid's columns allow) refreshed every second. Both sinks print each line's
// time as UTC once the clock is set (host_events::ntp_wall_time), with web::ntp the RTC's
// time marked `~` before that (ntp_rtc_time), the uptime since power-on with neither.
// With web::zoned_display among the options (<vtr/web/zoned_display.hpp>) the display shows
// canvas::zoned_sink in place of the grid: the operations as a waterfall and zones of evolving
// lines over a back buffer from alloc::pages_provider, painted by canvas::paint with the same
// status text (web_host::zoned_screen, <vtr/web_host/host_zoned_display.hpp>); without the
// option none of it is linked. Without a display (none, PixelBltOnly, or an image without the
// display's entry) the console alone is used, with no error; the console says which:
// `display: WxH, ...` or `display: none (why)`.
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
#include <vtr/allocators/pages.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/drain.hpp>
#include <vtr/log/paced.hpp>
#include <vtr/log/queued.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/text_grid/log_sink.hpp>
#include <vtr/web_host/display_out.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/web_host/host_input.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/log_feed_sink.hpp>
#include <vtr/web_host/machine.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web {
struct zoned_display; // <vtr/web/zoned_display.hpp>, which brings its display's parts
} // namespace vtr::web

namespace vtr::web::uefi_host {

// The display an event-log part draws instead of its text grid: none (`Zoned` false: the
// grid's sink, no screen of its own), or with web::zoned_display the zoned screen, which
// <vtr/web_host/host_zoned_display.hpp> gives.
template <bool Zoned, class GridSink>
struct display_of {
  struct no_screen {};
  using sink_type = GridSink;
  using screen_type = no_screen;
};

// Records the console's queue holds (log::queued_sink): how far the 115,200-baud console may
// fall behind the other sinks before it drops lines and says how many. About a second of
// the console's lines.
inline constexpr std::size_t console_records = 64;

// The console's queue: console_records records from the page heap, taken with the part and
// given back with it; none when the heap has no room (the console then prints only the
// notices of what it dropped).
class console_queue {
public:
  console_queue() noexcept
      : slots_(static_cast<log::record*>(alloc::pages::allocate(bytes, alignof(log::record)))) {
    if (slots_ != nullptr)
      for (std::size_t i = 0; i < console_records; ++i)
        ::new (static_cast<void*>(slots_ + i)) log::record;
  }
  console_queue(const console_queue&) = delete;
  console_queue& operator=(const console_queue&) = delete;
  // The records are trivially destructible: only their pages go back.
  ~console_queue() {
    if (slots_ != nullptr)
      alloc::pages::deallocate(slots_, bytes, alignof(log::record));
  }
  [[nodiscard]] std::span<log::record> slots() const noexcept {
    return slots_ != nullptr ? std::span<log::record>(slots_, console_records)
                             : std::span<log::record>();
  }

private:
  static constexpr std::size_t bytes = console_records * sizeof(log::record);
  log::record* slots_;
};

// The event-log part of the set over `Context` (<vtr/web_host/uefi_services.hpp>). With
// web::ntp the clock may give the firmware RTC's time first (host_ntp.hpp), so the sinks
// and the events mark it (`rtc`); without, they are the plain ones and pay nothing for it.
template <log::level Min, std::size_t Slots, class Context>
class option_part<event_log_at<Min, Slots>, Context> {
  static constexpr bool rtc = Context::template has<ntp>;
  // With web::live_log: the feed, and its sink after the display's.
  static constexpr bool live = Context::template has<live_log>;
  // With web::zoned_display: the display is the zoned screen, not the text grid.
  static constexpr bool zoned = Context::template has<zoned_display>;
  using text_sink_type = std::conditional_t<rtc, text_grid::marked_log_sink, text_grid::log_sink>;
  using zoned_of = display_of<zoned, text_sink_type>;

public:
  // The serial console, paced: its send suspends while the UART's FIFO is full
  // (<vtr/log/paced.hpp>), so a line never holds the only core for its transmit time. With
  // web::live_log it formats through a log::text_target, as the feed's sink does, so the
  // image holds one console formatter, not two.
  using paced_type = std::conditional_t<
      live, log::paced_console<platform::serial_console, exec::executor, rtc, log::text_target>,
      log::paced_console<platform::serial_console, exec::executor, rtc>>;
  // The console behind its own queue (<vtr/log/queued.hpp>, sent by its task beside the
  // drain): the drain frees the logger's ring as fast as the display and the feed take
  // records, and only the console falls behind, dropping and counting its own lines.
  using console_type = log::queued_sink<paced_type>;
  using grid_sink_type = typename zoned_of::sink_type; // the display's sink
  using display_type = web_host::display_out<grid_sink_type>;
  using feed_sinks = web_host::feed_sinks<live, rtc, console_type, display_type>;
  using sinks_type = typename feed_sinks::type;
  using events_type = web_host::host_events<event_log_at<Min, Slots>, sinks_type, rtc, time_source>;

  // Throws: `out_of_space` with web::live_log, when the page heap has no room for its ring.
  explicit option_part(const Context& context) noexcept(!live)
      : running_(&context.running), feed_(context.running.ex, live_records(context)),
        events_(detail::stack_clock(),
                feed_sinks::make(
                    feed_, time::instant{},
                    console_type(paced_type(platform::serial_console{}, context.running.ex,
                                            {.colors = true, .uptime_origin = time::instant{}}),
                                 console_queue_.slots()),
                    display_type{open_screen(context)})) {
    if constexpr (rtc)
      holdover_ = time::seconds(context.template option<ntp>().holdover_s);
    events_.start_levels(context.template option<event_log_at<Min, Slots>>());
#ifdef VTR_WEB_HOST_EVENT_LOG
    // The acknowledgments, from the tap the receive loop calls in such an image (host_input.hpp).
    listen_host_input(events_.deliveries());
#endif
    // The DHCP host is the set's reported_dhcp_host (uefi_services.hpp, with the event log).
    static_cast<typename Context::dhcp_host&>(context.running.host)
        .report_to(this, &option_part::dhcp_changed);
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The drain until `stop`; the console's task beside it, and with a display its paint
  // task.
  vtr::task<void> run(io::cancel_token stop) {
    running_->ex.spawn(events_.logger().sinks().template get<0>().run(running_->ex, stop));
    if constexpr (zoned) {
      if (screen_.opened())
        running_->ex.spawn(screen_.paint(running_->ex, *this, stop));
    } else if (sink_) {
      running_->ex.spawn(text_grid::paint(*sink_, running_->ex, *this, stop));
    }
    return log::drain(events_.logger(), running_->ex, stop);
  }

  // The host's hooks: a lease bound or given up, a carrier change. A lease's exchange in
  // progress (dhcp_changed) ends here with the lease, as its operation's end.
  void address_changed() noexcept {
    const io::ipv4_address address = running_->stack.interface().address;
    if (address == io::ipv4_address{})
      events_.address_lost(lease_);
    else
      events_.address(lease_, address, running_->host.dns_server());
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
    web_host::ntp_marks marks;
    if constexpr (rtc)
      marks = events_.ntp_marks_at(now, holdover_);
    sink.status(web_host::format_status(
        text, running_->stack.interface().address, now - time::instant{}, events_.requests(),
        events_.ntp_status(now), v6, marks, grid_->layout().columns));
  }
  // With web::zoned_display, the zoned paint task's (canvas::zoned_status_source): the same
  // status without its requests' count (zoned_screen::without_requests), in the bar's
  // columns.
  template <class Sink>
    requires(zoned && !std::is_base_of_v<text_grid::log_sink, Sink>)
  void refresh(Sink& sink, time::instant now) noexcept {
    char text[128];
    io::ipv6_address v6{};
    if constexpr (Context::template has<ipv6>)
      if (view_ != nullptr)
        v6 = view_->global();
    web_host::ntp_marks marks;
    if constexpr (rtc)
      marks = events_.ntp_marks_at(now, holdover_);
    const std::string_view line = web_host::format_status(
        text, running_->stack.interface().address, now - time::instant{}, events_.requests(),
        events_.ntp_status(now), v6, marks, screen_.columns());
    screen_.show_busy(now);
    sink.status(screen_.without_requests(text, line.size()));
  }

  [[nodiscard]] events_type& events() noexcept { return events_; }
  // With web::live_log: the feed the application's view shows (the set, once it is built).
  [[nodiscard]] web::log_feed& feed() noexcept
    requires live
  {
    return feed_;
  }

private:
  // The DHCP client's state change (reported_dhcp_host's hook), to the event log's lease
  // operation.
  static void dhcp_changed(void* target, dhcp::state from, dhcp::state to,
                           io::ipv4_address address) noexcept {
    auto* self = static_cast<option_part*>(target);
    self->events_.dhcp_state(self->lease_, from, to, address);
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

  // The display's sink: the zoned screen's with web::zoned_display, else the grid's.
  grid_sink_type* open_screen(const Context& context) noexcept {
    if constexpr (zoned) {
      return screen_.open(context);
    } else {
      (void)context;
      return open_display();
    }
  }

  // The display's grid and sink over the firmware's framebuffer, or null (the console says
  // which). Called once, while the part is built.
  text_sink_type* open_display() noexcept {
    const auto view = platform::display();
    if (!view) {
      platform::print("display: none (%s)\n", uefi::describe(view.error()));
      return nullptr;
    }
    const std::size_t cells = text_grid::cells_needed(*view);
    auto memory =
        alloc::pages_provider::allocate(cells * sizeof(text_grid::cell), alignof(text_grid::cell));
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

  typename Context::machine_type* running_;
  std::optional<text_grid::grid> grid_; // the display's grid; open_display sets it
  std::optional<text_sink_type> sink_;  // its log sink; likewise
  // With web::zoned_display, the display instead (opened at construction); else nothing.
  [[no_unique_address]] typename zoned_of::screen_type screen_;
  // With web::live_log: the feed, before the sinks that write it.
  [[no_unique_address]] typename feed_sinks::feed_type feed_;
  console_queue console_queue_; // the console's queue, before the sinks that hold it
  events_type events_;          // after the sink, which it writes to
  // The lease exchange's operation while one is open (log::op_parts; id 0: none): set by
  // dhcp_changed, ended by address_changed or dhcp_changed.
  log::op_parts lease_{};
  struct no_view {};
  struct no_holdover {};
  // With web::ntp: its holdover, past which the status line says so; set at construction.
  [[no_unique_address]] std::conditional_t<rtc, time::duration, no_holdover> holdover_{};
  // With web::ipv6: the IPv6 part's view, set by use_ipv6.
  [[no_unique_address]] std::conditional_t<Context::template has<ipv6>, const web_host::ipv6_view*,
                                           no_view> view_{};
};

} // namespace vtr::web::uefi_host
