// The UEFI web host's service set for an application with host options (decision 0104):
// what `web::run<Api>(options..., state...)` runs on the machine (<vtr/web/app.hpp>), and
// what an image whose handler is more than a route table runs through run_services with the
// same options (examples/web-app/uefi.cpp). It serves the application's handler on port 80
// (http::serve, or the HTTPS part's server on both ports), and runs each option's part
// beside it: a part is `option_part<Option, Context>`, which the option's header defines
// (<vtr/web_host/host_https.hpp>, host_mdns.hpp, host_test_services.hpp), so an image that
// passes no option holds no part's code. The connection limit (web::connection_limit, or
// web_host::default_connection_limit) is served at once over every port; the stack's
// connection table holds it and each option's own connections, its other tables
// default_limits plus every option's needs (options.hpp, stack_limits_for), at run time.
// With web::ipv6 the stack has IPv6 and every listener is a dual-stack one. Once built, the
// set prints its limits and the memory they imply at worst (print_limits).
//
// The application `App` is built after the parts, from (machine_type&, const set&,
// state...), and gives `handler()`, the HTTP handler served. Optional members:
//   using frames_type = ...;         every coroutine frame of the set (the server's
//                                    connections, the parts') comes from one of these, which
//                                    the set owns; the platform default otherwise
//   http::server_config server_config() const   the server's settings
//                                    (web_host::server_config() otherwise)
//   vtr::task<void> run(io::cancel_token)   spawned beside the server (a counter dump)
// A part may have:
//   vtr::task<void> run(io::cancel_token)   spawned beside the server
//   void address_changed() noexcept, void link_changed(bool up) noexcept   the host's hooks
//   static constexpr bool reports_ready = true   it prints the ready line, not the host
//   void report_to(const reports_of<Context>&) noexcept   with web::event_log, called once
//                                    every part is built: where its events go
//   void use_ipv6(const web_host::ipv6_view&) noexcept   with web::ipv6, likewise: the
//                                    IPv6 part's view of the addresses and DNS servers
//   void ipv6_changed() noexcept     with web::ipv6: after each change of that view
// With web::link_local the link-local part's address changes reach every part's
// address_changed as the host's do. With web::mdns and a self-signed web::https, the name
// the mDNS part answers for reaches the HTTPS part's `named` (watch_names).
// and the HTTPS part `serve(plain_listener, handler, cfg, stats, stop)`, which serves the
// handler on port 80 and on its own port in place of http::serve. With web::event_log
// (<vtr/web_host/host_log.hpp>) the handler served is the application's wrapped in
// web_host::logged_handler over that part's events; without it, the application's own.
#pragma once

#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/limits_report.hpp>
#include <vtr/web_host/metrics_fill.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/reports.hpp>
#include <vtr/web_host/request_counts.hpp>
#include <vtr/web_host/request_log.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web {
struct mdns;          // <vtr/web/mdns.hpp>
struct ipv6;          // <vtr/web/ipv6.hpp>
struct link_local;    // <vtr/web/link_local.hpp>
struct h3;            // <vtr/web/h3.hpp>
struct zoned_display; // <vtr/web/zoned_display.hpp>
} // namespace vtr::web

namespace vtr::web_host {
struct ipv6_view; // <vtr/web_host/native_ipv6.hpp>
} // namespace vtr::web_host

namespace vtr::web::uefi_host {

// What each option's part is built from: the machine, the set's frame source, and every
// option of the set, so a part may read another's (mDNS advertises the HTTPS port).
template <class Nic, class Frames, class... Options>
struct part_context {
  using nic_type = Nic;
  using frames_type = Frames;
  // Whether the set has option `O`.
  template <class O>
  static constexpr bool has = web_host::has_option<O, Options...>;
  // The set's web::https (its type says whether credentials were given), or void.
  using https_type = web_host::https_of<Options...>;
  static constexpr bool secure = !std::is_void_v<https_type>;
  // web::ipv6: every listener is the stack's dual-stack one (both families on its port).
  static constexpr bool dual = has<ipv6>;
  using listener_type =
      std::conditional_t<dual, net::legacy::tcp6_listener, net::legacy::tcp_listener>;
  using log_option = web_host::event_log_of<Options...>; // void: no event log
  // web::link_local: the DHCP client asks for broadcast replies while it holds no lease, and
  // shares the stack's probe series with the link-local agent.
  // web::event_log: it follows the exchange too (reported_dhcp_host), for the log's lease
  // operation.
  using base_dhcp_host =
      std::conditional_t<has<link_local>, link_local_dhcp_host, console_dhcp_host>;
  using dhcp_host = std::conditional_t<std::is_void_v<log_option>, base_dhcp_host,
                                       reported_dhcp_host<base_dhcp_host>>;
  using machine_type = nic_machine<Nic, dhcp_host>;

  // Listens on `port` in the set's families; panics when it cannot (listen_or_panic).
  static listener_type listen(net::stack& st, std::uint16_t port) noexcept {
    if constexpr (dual)
      return listen6_or_panic(st, port);
    else
      return listen_or_panic(st, port);
  }

  machine_type& running;
  Frames& frames;
  std::tuple<const Options&...> options; // run's arguments: they outlive the set
  unsigned connections;                  // the connection limit, served over every port

  // The set's option `O`.
  template <class O>
  [[nodiscard]] const O& option() const noexcept {
    return std::get<const O&>(options);
  }
};

// The part `Option` adds to a set over `Context` (a part_context): defined by the option's
// header (the header comment).
template <class Option, class Context>
class option_part;

// web::connection_limit's part: nothing of its own; the set serves the limit
// (part_context::connections) and sizes the stack for it (stack_limits).
template <class Context>
class option_part<connection_limit, Context> {
public:
  explicit option_part(const Context&) noexcept {}
};

namespace detail {
// The events type of the event-log part for `Option` over `Context` (void: no event log).
template <class Option, class Context>
struct events_of {
  using type = typename option_part<Option, Context>::events_type;
};
// No event log: no events.
template <class Context>
struct events_of<void, Context> {
  using type = void;
};

template <class App>
struct frames_of {
  using type = alloc::default_pool;
};
template <class App>
  requires requires { typename App::frames_type; }
struct frames_of<App> {
  using type = typename App::frames_type;
};

template <class Part>
concept ready_reporter = requires { requires Part::reports_ready; };
template <class Part>
concept address_watcher = requires(Part& p) { p.address_changed(); };
template <class Part>
concept link_watcher = requires(Part& p) { p.link_changed(true); };
template <class Part>
concept ipv6_watcher = requires(Part& p) { p.ipv6_changed(); };

// Points `part` at `reports`, when it reports.
template <class Part, class Reports>
void report_to(Part& part, const Reports& reports) noexcept {
  if constexpr (requires { part.report_to(reports); })
    part.report_to(reports);
}
} // namespace detail

// What a part over `Context` reports to (web_host::reports_for its event log's events): the
// option_services set points every part that has `report_to` at the log once all are built.
template <class Context>
using reports_of =
    web_host::reports_for<typename detail::events_of<typename Context::log_option, Context>::type>;

// `App` on port 80 with the parts of `Options...` (the header comment), on `Nic`.
template <class App, class Nic, class... Options>
class option_services {
public:
  using frames_type = typename detail::frames_of<App>::type;
  using context_type = part_context<Nic, frames_type, Options...>;
  template <class O>
  using part_type = option_part<O, context_type>;
  template <class O>
  static constexpr bool has = context_type::template has<O>;
  static constexpr bool secure = context_type::secure;
  static constexpr bool metered = has<web::metrics>;
  static constexpr bool h3_served = has<web::h3>; // with web::https, which it needs
  using listener_type = typename context_type::listener_type;
  // The stack links what default_limits and the options' needs ask (IPv6 with web::ipv6);
  // its tables, at run time, hold the connection limit and the options' own connections.
  static constexpr net::stack_protocols stack_protocols =
      net::protocols_of(web_host::with_needs(default_limits, web_host::needs_of<Options...>));
  template <class... State>
  static net::stack_limits stack_limits(std::tuple<const Options&...> options,
                                        const State&... /*state*/) noexcept {
    return web_host::stack_limits_for<Options...>(default_limits,
                                                  web_host::connection_limit_of(options));
  }
  static constexpr bool reports_ready = (detail::ready_reporter<part_type<Options>> || ...);
  // With web::zoned_display the run loop times its idle waits: the status bar's busy share.
  static constexpr bool measures_busy = has<web::zoned_display>;
  using log_option = web_host::event_log_of<Options...>;
  using events_type = typename detail::events_of<log_option, context_type>::type;
  using handler_type = std::remove_reference_t<decltype(std::declval<App&>().handler())>;
  using dhcp_host = typename context_type::dhcp_host; // run_services builds the machine on it
  using machine_type = typename context_type::machine_type;

  // `running` lives as the image, and so do `options` (run never returns once serving).
  template <class... State>
  option_services(machine_type& running, std::tuple<const Options&...> options, State&&... state)
      : machine_(&running), connections_(web_host::connection_limit_of(options)),
        listener_(context_type::listen(running.stack, 80)),
        parts_(context_of<Options>(running, options)...),
        app_(running, *this, std::forward<State>(state)...), cfg_(config_of(app_)),
        counter_(events()),
        served_(app_.handler(), web_host::served_events(counter_, events()), causes_of(app_)) {
    (void)options;                     // unused when there is no option
    if constexpr (has<web::stability>) // the NTP service's record, to the application's view
      std::get<part_type<web::ntp>>(parts_).service().show_stability(app_.view());
    if constexpr (metered) { // the counters and the pools, to the view, timed from now
      started_ = running.ex.now();
      list_pools();
      app_.view().show_metrics(&metrics_of, this);
    }
    if constexpr (has<web::live_log>) { // the event log's feed, to the view
      static_assert(!std::is_void_v<log_option>, "web::live_log needs web::event_log");
      app_.view().show_live_log(std::get<part_type<log_option>>(parts_).feed());
    }
    if constexpr (secure)
      std::get<part_type<typename context_type::https_type>>(parts_).connect(app_);
    if constexpr (!std::is_void_v<log_option>) {
      const web_host::reports_for<events_type> reports{events()};
      std::apply([&](auto&... part) { (detail::report_to(part, reports), ...); }, parts_);
    }
    if constexpr (has<ipv6>) {
      // The IPv6 part's view to the parts that read it, and its changes to those that watch.
      auto& watch = std::get<part_type<ipv6>>(parts_);
      std::apply([&](auto&... part) { (use_ipv6(part, watch.view()), ...); }, parts_);
      watch.watch(&ipv6_changed, this);
    }
    if constexpr (has<link_local>) // its addresses to every part that watches addresses
      std::get<part_type<link_local>>(parts_).watch(&addresses_changed, this);
    if constexpr (has<mdns> && web_host::makes_identity<typename context_type::https_type>) {
      // The name mDNS answers for to the HTTPS part, whose certificate names it.
      using https_part = part_type<typename context_type::https_type>;
      std::get<part_type<mdns>>(parts_).watch_names(&https_part::named,
                                                    &std::get<https_part>(parts_));
    }
    if constexpr (has<mdns> && !std::is_void_v<log_option>) // the name, to a zoned display
      show_name(std::get<part_type<log_option>>(parts_), std::get<part_type<mdns>>(parts_));
    if constexpr (h3_served)
      print_limits(limits_report(), h3_bytes());
    else
      print_limits(limits_report());
  }
  option_services(const option_services&) = delete;
  option_services& operator=(const option_services&) = delete;

  // The parts' and the application's tasks, then the server, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    start_tasks(stop);
    return serve(stop);
  }

  // The host's hooks, to every part that has them.
  void address_changed() noexcept
    requires(detail::address_watcher<part_type<Options>> || ...)
  {
    std::apply([](auto&... part) { (tell_address(part), ...); }, parts_);
  }
  void link_changed(bool up) noexcept
    requires(detail::link_watcher<part_type<Options>> || ...)
  {
    std::apply([up](auto&... part) { (tell_link(part, up), ...); }, parts_);
  }

  // For the application's counters: the server's, each part, the frame source.
  [[nodiscard]] const http::server_stats& server_stats() const noexcept { return stats_; }
  template <class O>
  [[nodiscard]] const part_type<O>& part() const noexcept {
    return std::get<part_type<O>>(parts_);
  }
  // A part, for the application built after the parts (the NTP part's clock).
  template <class O>
  [[nodiscard]] part_type<O>& part() noexcept {
    return std::get<part_type<O>>(parts_);
  }
  // The memory the set's limits imply at worst (limits_report.hpp), the RAM present unset:
  // what the constructor prints. Every page run counted as the system page heap holds it
  // (a power of two pages).
  [[nodiscard]] web_host::limits_report limits_report() const noexcept {
    web_host::memory_inputs in{.stack = machine_->stack.limits(),
                               .connections = connections_,
                               .head_bytes = cfg_.limits.max_head,
                               .tcp_rx = tcp_rx,
                               .tcp_tx = tcp_tx,
                               .input_buffer = conn_buffer_bytes,
                               .response_buffer = resp_buffer_bytes};
    if constexpr (requires { requires handler_type::pulls_body; }) // a body route's body
      in.body_bytes = web_host::pulled_body_bytes(cfg_.limits.max_body);
    if constexpr (secure) {
      in.tls_connections = connections_ - web_host::reserve_for(connections_);
      in.tls_slot = part_type<typename context_type::https_type>::server_type::slot_bytes;
    }
    // The stack accepted these limits when it was built, so the count does not throw.
    return web_host::report_limits<stack_protocols>(in, [](std::size_t bytes) -> std::size_t {
      return alloc::page_bytes << alloc::page_order(bytes, net::stack::table_align);
    });
  }
  // With web::h3: the memory its QUIC connections' slots hold while it serves, at worst
  // with the rest (decision 0116 amendment A6), what the constructor prints beside the report.
  [[nodiscard]] std::uint64_t h3_bytes() const noexcept
    requires h3_served
  {
    const auto& h3 = std::get<part_type<typename context_type::https_type>>(parts_).h3_part();
    return std::uint64_t{h3.service.connections()} * h3.service.slot_most;
  }
  [[nodiscard]] frames_type& frames() noexcept {
    if constexpr (owns_frames)
      return frames_;
    else
      return vtr::default_frames;
  }
  // The event log's events, or null without one (the application's fetcher reports there).
  events_type* events() noexcept {
    if constexpr (std::is_void_v<log_option>)
      return nullptr;
    else
      return &std::get<part_type<log_option>>(parts_).events();
  }

private:
  static constexpr bool owns_frames = !std::is_same_v<frames_type, alloc::default_pool>;
  struct no_frames {};
  struct not_metered {};
  struct no_pools {};

  // The view's metrics hook (`set` is this), with web::metrics: the server's, the router's,
  // the HTTPS part's, the native stack's, the DHCP client's and the mDNS part's counters,
  // and with web::zoned_display and a display the paint task's, read now.
  static void metrics_of(const void* set, web::server_metrics& out) noexcept {
    const auto* self = static_cast<const option_services*>(set);
    web_host::fill_http(out, self->machine_->ex.now() - self->started_, self->stats_,
                        self->app_.router_stats());
    if constexpr (secure) {
      const auto& https =
          std::get<part_type<typename context_type::https_type>>(self->parts_).server();
      if constexpr (requires { https.versions().stats; })
        web_host::fill_requests(out, self->counter_.counts(), self->stats_,
                                &https.versions().stats);
      else
        web_host::fill_requests(out, self->counter_.counts(), self->stats_);
      web_host::fill_tls(out, https.stats());
      if constexpr (h3_served)
        web_host::fill_h3(
            out,
            std::get<part_type<typename context_type::https_type>>(self->parts_).h3_part().service);
    } else {
      web_host::fill_requests(out, self->counter_.counts(), self->stats_);
    }
    web_host::fill_stack(out, self->machine_->stack.stats());
    web_host::fill_dhcp(out, self->machine_->dhcp.stats());
    if constexpr (has<mdns>)
      web_host::fill_mdns(out, std::get<part_type<mdns>>(self->parts_).stats());
    self->pools_.fill_memory(out, arena_memory());
    if constexpr (!std::is_void_v<log_option>) {
      const auto& log = std::get<part_type<log_option>>(self->parts_);
      if constexpr (requires { log.display_stats(); })
        if (const auto* shown = log.display_stats())
          web_host::fill_display(out, *shown);
    }
  }
  // With web::metrics, once the parts and the application are built: the machine's pools,
  // the stack's connection buffers, the fetcher's (when the table fetches) and each part's
  // (its list_pools), into pools_.
  void list_pools() noexcept {
    const machine& running = *machine_;
    pools_.add("conn", conn_pool());
    pools_.add("resp", resp_pool());
    pools_.add("rx", running.rx_pool);
    pools_.add("tx", running.tx_pool);
    pools_.add("reasm", running.reasm_pool);
    pools_.add("dhcp", running.dhcp_pool);
    const net::tcp_pools tcp = detail::tcp_pools().pools();
    pools_.add("tcp rx", *tcp.rx);
    pools_.add("tcp tx", *tcp.tx);
    if constexpr (requires { App::list_pools(pools_); })
      App::list_pools(pools_);
    std::apply([&](const auto&... part) { (list_pools_of(part), ...); }, parts_);
  }
  template <class Part>
  void list_pools_of(const Part& part) noexcept {
    if constexpr (requires { part.list_pools(pools_); })
      part.list_pools(pools_);
  }

  template <class O>
  context_type context_of(machine_type& running, std::tuple<const Options&...> options) noexcept {
    return context_type{running, frames(), options, connections_};
  }
  static http::server_config config_of(const App& app) noexcept {
    if constexpr (requires { app.server_config(); })
      return app.server_config();
    else
      return web_host::server_config();
  }
  // The cause the router gives a handler's web::cause (application::causes), or null for an
  // application with none (the web app's own uefi_app).
  static web::cause_source* causes_of(App& app) noexcept {
    if constexpr (requires { app.causes(); })
      return app.causes();
    else
      return nullptr;
  }
  template <class Part>
  static void tell_address(Part& part) noexcept {
    if constexpr (detail::address_watcher<Part>)
      part.address_changed();
  }
  template <class Part>
  static void tell_link(Part& part, bool up) noexcept {
    if constexpr (detail::link_watcher<Part>)
      part.link_changed(up);
  }
  // The name `names` (the mDNS part) answers now, as show_name takes it.
  template <class Names>
  static const char* name_of(const void* names) noexcept {
    return static_cast<const Names*>(names)->hostname();
  }
  // To a part that shows the name (the event log's, with web::zoned_display), its source.
  template <class Part, class Names>
  static void show_name(Part& part, const Names& names) noexcept {
    if constexpr (requires { part.show_name(&name_of<Names>, &names); })
      part.show_name(&name_of<Names>, &names);
  }
  template <class Part>
  static void use_ipv6(Part& part, const web_host::ipv6_view& view) noexcept {
    if constexpr (requires { part.use_ipv6(view); })
      part.use_ipv6(view);
  }
  template <class Part>
  static void tell_ipv6(Part& part) noexcept {
    if constexpr (detail::ipv6_watcher<Part>)
      part.ipv6_changed();
  }
  // The IPv6 part's watch saw a change (`set` is this): to every part that watches.
  static void ipv6_changed(void* set) noexcept {
    std::apply([](auto&... part) { (tell_ipv6(part), ...); },
               static_cast<option_services*>(set)->parts_);
  }
  // The link-local part bound or dropped an address (`set` is this): as the host's hook.
  static void addresses_changed(void* set) noexcept {
    std::apply([](auto&... part) { (tell_address(part), ...); },
               static_cast<option_services*>(set)->parts_);
  }
  template <class Part>
  void start(Part& part, io::cancel_token stop) {
    if constexpr (requires { part.run(stop); })
      machine_->ex.spawn(part.run(stop));
  }
  void start_tasks(io::cancel_token stop) {
    std::apply([&](auto&... part) { (start(part, stop), ...); }, parts_);
    if constexpr (requires { app_.run(stop); })
      machine_->ex.spawn(app_.run(stop));
  }
  vtr::task<void> serve(io::cancel_token stop) {
    if constexpr (secure)
      return std::get<part_type<typename context_type::https_type>>(parts_).serve(
          listener_, served_.get(), cfg_, stats_, stop);
    else
      return http::serve(listener_, machine_->ex, machine_->ex, conn_pool(), resp_pool(),
                         served_.get(), cfg_, stats_, connections_, stop, frames(), arena_memory());
  }

  machine_type* machine_;
  unsigned connections_; // served at once over every port (web::connection_limit)
  [[no_unique_address]] std::conditional_t<owns_frames, frames_type, no_frames> frames_{};
  listener_type listener_; // port 80, both families with web::ipv6
  http::server_stats stats_{};
  std::tuple<part_type<Options>...> parts_; // before the application, which reads them
  App app_;
  http::server_config cfg_;
  // With web::metrics, the requests by version and status class; else empty.
  [[no_unique_address]] web_host::request_counter_for<metered, events_type> counter_;
  // The application's handler, or with web::metrics or web::event_log that handler with each
  // request counted or logged.
  web_host::served_handler<handler_type, web_host::served_events_for<metered, events_type>> served_;
  // With web::metrics: when the set was built, /metrics' uptime_s counts from (set once).
  [[no_unique_address]] std::conditional_t<metered, time::instant, not_metered> started_{};
  // With web::metrics: the pools /metrics' memory gauges read (list_pools, once).
  // (no_pools, not not_metered: two empty members of one type would take distinct bytes).
  [[no_unique_address]] std::conditional_t<metered, web_host::pool_registry, no_pools> pools_;
};

} // namespace vtr::web::uefi_host
