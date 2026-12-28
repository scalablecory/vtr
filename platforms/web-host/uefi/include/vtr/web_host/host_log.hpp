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
// With web::zoned_display the part also records the boot's steps (log::cat::boot), each at
// the instant it happened, so the display's first screen is the boot's timeline, which the
// first requests then push out of its zone: the platform ready, with its memory (at the
// platform's own "boot:" total, before the logger existed: host_boot.hpp), the NIC (when its
// bring-up returned), the first address (when the lease bound it), the listeners accepting
// (when the drain starts, the services built), and with web::ntp the clock synchronized (at
// its first adjustment). They are asides (log::logger::aside_at): the console, which printed
// those steps already, shows none; /log (web::live_log) and the display show each, one line
// a step, once per boot (hello-web's log.js leaves cat::boot out of its text log, as the
// console: change both). Records only: nothing is kept for them past the logger's ring.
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
#include <vtr/web_host/boot_steps.hpp>
#include <vtr/web_host/console_queue.hpp>
#include <vtr/web_host/display_out.hpp>
#include <vtr/web_host/event_log.hpp>
#include <vtr/web_host/host_boot.hpp>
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
// <vtr/web_host/host_zoned_display.hpp> gives (`V6`: with web::ipv6, for its scan code).
template <bool Zoned, class GridSink, bool V6 = false>
struct display_of {
  struct no_screen {};
  using sink_type = GridSink;
  using screen_type = no_screen;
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
  using zoned_of = display_of<zoned, text_sink_type, Context::template has<ipv6>>;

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
        console_queue_(console_option(context)),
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
    if constexpr (zoned)
      record_early_boot();
#ifdef VTR_WEB_HOST_EVENT_LOG
    // The acknowledgments, from the tap the receive loop calls in such an image (host_input.hpp).
    listen_host_input(events_.deliveries());
#endif
    // The DHCP host is the set's reported_dhcp_host (uefi_services.hpp, with the event log).
    static_cast<typename Context::dhcp_host&>(context.running.host)
        .report_to(this, &option_part::dhcp_changed, &option_part::dhcp_waits);
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // The drain until `stop`; the console's task beside it, and with a display its paint
  // task.
  vtr::task<void> run(io::cancel_token stop) {
    if constexpr (zoned) { // the boot's step: every listener made, the services' tasks next
      auto& lg = events_.logger();
      if constexpr (Context::secure)
        lg.template aside_at<log::level::info, log::cat::boot,
                             "listening: HTTP on port 80, HTTPS on 443">(running_->ex.now());
      else
        lg.template aside_at<log::level::info, log::cat::boot, "listening: HTTP on port 80">(
            running_->ex.now());
    }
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
    if constexpr (zoned) // the boot's step: the first address bound
      boot_.address(events_.logger(), running_->ex.now(), address);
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
    if constexpr (rtc) {
      marks = events_.ntp_marks_at(now, holdover_);
      // The boot's step: the clock synchronized, at its adjustment (this runs each second:
      // the first status that is synchronized names the first adjustment's instant).
      if (const web_host::ntp_sync sync = events_.ntp_status(now); sync.synchronized)
        boot_.clock(events_.logger(), now - sync.ago, sync.stratum);
    }
    const std::string_view line = web_host::format_status(
        text, running_->stack.interface().address, now - time::instant{}, events_.requests(),
        events_.ntp_status(now), v6, marks, screen_.columns());
    screen_.show_busy(now);
    screen_.show_code(running_->stack.interface().address, v6);
    sink.status(screen_.without_requests(text, line.size()));
  }
  // With web::zoned_display and web::mdns: the name the responder answers now, under the
  // display's scan code (the set, once every part is built). `from` must outlive the part.
  void show_name(const char* (*name)(const void*), const void* from) noexcept
    requires zoned
  {
    screen_.name_from(name, from);
  }

  [[nodiscard]] events_type& events() noexcept { return events_; }
  // With web::zoned_display: the display's paint task's counters (canvas::zoned_stats, for
  // /metrics' display), or null without a display.
  [[nodiscard]] auto display_stats() const noexcept
    requires zoned
  {
    return screen_.stats();
  }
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
  // What the client waits on (reported_dhcp_host's other hook), a wait of the lease's open
  // operation (decision 0244 amendment A4): "offer" or "answer" until the retransmission,
  // "timer" for the conflict check's, each with the timer's deadline (the client's Timers are
  // the executor, whose clock the logger reads). A wait's end writes no record: the client
  // ends one only by a state change, whose record (dhcp_state's, or the lease's end at
  // bound) follows in the same step and takes the wait away, so /log's ring holds one line
  // per wait.
  static void dhcp_waits(void* target, const dhcp::wait& started) noexcept {
    auto* self = static_cast<option_part*>(target);
    typename events_type::lease_op op =
        self->events_.logger().template resume<log::level::info, log::cat::dhcp>(self->lease_);
    if (op.open()) {
      if (started.what == dhcp::wait::on::offer)
        op.template wait<"offer">(started.until);
      else if (started.what == dhcp::wait::on::answer)
        op.template wait<"answer">(started.until);
      else
        op.template wait<"timer">(started.until);
    }
    self->lease_ = op.release();
  }

  // With web::zoned_display, the boot's steps taken before the part was built: the platform
  // ready, with its memory, and the NIC, each at its own instant (host_boot.hpp).
  void record_early_boot() noexcept {
    auto& lg = events_.logger();
    if (const auto ready = platform_ready(detail::stack_clock()))
      lg.template aside_at<log::level::info, log::cat::boot,
                           "platform ready, {mib} MiB of memory in {regions} regions">(
          *ready, static_cast<std::uint64_t>(platform::memory().capacity() >> 20),
          static_cast<std::uint64_t>(platform::memory().regions()));
    if (const boot_nic& nic = noted_nic(); nic.known)
      lg.template aside_at<log::level::info, log::cat::boot, "NIC up, link {link}">(
          nic.at, std::string_view(nic.link_up ? "up" : "down"));
  }

  // The event-log option, for the console's queue (none when it is not valid(), which the
  // console says once).
  static const event_log_at<Min, Slots>& console_option(const Context& context) noexcept {
    const auto& option = context.template option<event_log_at<Min, Slots>>();
    if (!option.valid())
      platform::print("console: a queue of %u records is not valid; none\n",
                      static_cast<unsigned>(option.console_records));
    return option;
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
  web_host::console_queue console_queue_; // the console's queue, before the sinks that hold it
  events_type events_;                    // after the sink, which it writes to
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
  // With web::zoned_display, which boot steps have been recorded (the header comment): the
  // first address, the clock; given each change by address_changed and refresh.
  struct no_boot {};
  [[no_unique_address]] std::conditional_t<zoned, web_host::boot_steps, no_boot> boot_{};
};

} // namespace vtr::web::uefi_host
