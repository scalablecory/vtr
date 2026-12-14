// The UEFI web host's service set for an application with host options (decision 0104):
// what `web::run<Api>(options..., state...)` runs on the machine (<vtr/web/app.hpp>), and
// what an image whose handler is more than a route table runs through run_services with the
// same options (examples/web-app/uefi.cpp). It serves the application's handler on port 80
// (http::serve, or the HTTPS part's server on both ports), and runs each option's part
// beside it: a part is `option_part<Option, Context>`, which the option's header defines
// (<vtr/web_host/host_https.hpp>, host_mdns.hpp, host_test_services.hpp), so an image that
// passes no option holds no part's code. The stack's tables are default_limits plus every
// option's needs (options.hpp), summed at compile time.
//
// The application `App` is built after the parts, from (nic_machine<Nic>&, const set&,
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
// and the HTTPS part `serve(plain_listener, handler, cfg, stats, stop)`, which serves the
// handler on port 80 and on its own port in place of http::serve.
#pragma once

#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/uefi.hpp>

namespace vtr::web {
struct https; // <vtr/web/https.hpp>
struct mdns;  // <vtr/web/mdns.hpp>
} // namespace vtr::web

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
  static constexpr bool secure = has<https>;

  nic_machine<Nic>& running;
  Frames& frames;
  std::tuple<const Options&...> options; // run's arguments: they outlive the set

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

namespace detail {
template <class App>
struct frames_of {
  using type = alloc::default_pool;
};
template <class App>
  requires requires { typename App::frames_type; }
struct frames_of<App> {
  using type = typename App::frames_type;
};

// `base` with `needs` added.
consteval net::stack_limits plus(net::stack_limits base, web_host::option_needs needs) noexcept {
  base.connections += needs.connections;
  base.listeners += needs.listeners;
  base.udp_sockets += needs.udp_sockets;
  return base;
}

template <class Part>
concept ready_reporter = requires { requires Part::reports_ready; };
template <class Part>
concept address_watcher = requires(Part& p) { p.address_changed(); };
template <class Part>
concept link_watcher = requires(Part& p) { p.link_changed(true); };
} // namespace detail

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
  static constexpr net::stack_limits stack_limits =
      detail::plus(default_limits, web_host::needs_of<Options...>);
  static constexpr bool reports_ready = (detail::ready_reporter<part_type<Options>> || ...);

  // `running` lives as the image, and so do `options` (run never returns once serving).
  template <class... State>
  option_services(nic_machine<Nic>& running, std::tuple<const Options&...> options,
                  State&&... state)
      : machine_(&running), listener_(listen_or_panic(running.stack, 80)),
        parts_(context_of<Options>(running, options)...),
        app_(running, *this, std::forward<State>(state)...), cfg_(config_of(app_)) {
    (void)options; // unused when there is no option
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
  [[nodiscard]] frames_type& frames() noexcept {
    if constexpr (owns_frames)
      return frames_;
    else
      return vtr::default_frames;
  }

private:
  static constexpr bool owns_frames = !std::is_same_v<frames_type, alloc::default_pool>;
  struct no_frames {};

  template <class O>
  context_type context_of(nic_machine<Nic>& running,
                          std::tuple<const Options&...> options) noexcept {
    return context_type{running, frames(), options};
  }
  static http::server_config config_of(const App& app) noexcept {
    if constexpr (requires { app.server_config(); })
      return app.server_config();
    else
      return web_host::server_config();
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
      return std::get<part_type<https>>(parts_).serve(listener_, app_.handler(), cfg_, stats_,
                                                      stop);
    else
      return http::serve(listener_, machine_->ex, machine_->ex, conn_pool(), resp_pool(),
                         app_.handler(), cfg_, stats_, web_host::max_connections, stop, frames());
  }

  nic_machine<Nic>* machine_;
  [[no_unique_address]] std::conditional_t<owns_frames, frames_type, no_frames> frames_{};
  net::legacy::tcp_listener listener_; // port 80
  http::server_stats stats_{};
  std::tuple<part_type<Options>...> parts_; // before the application, which reads them
  App app_;
  http::server_config cfg_;
};

} // namespace vtr::web::uefi_host
