// What every web host (linux, uefi, sim: platforms/web-host/README.md) shares behind
// `web::run<Api>(state...)`: the application's state objects kept for the server's life,
// the router over them, the server's settings, the NTP clock bound only with web::ntp, and
// the fetcher bound only when the table takes one. A host supplies the I/O (a listener, sockets,
// timers, a resolver's server) and calls these; the application file sees none of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/web/fetch.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web_host/limits.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {
struct ntp;       // <vtr/web_host/ntp_option.hpp>
class wall_clock; // <vtr/web/wall_clock.hpp>
} // namespace vtr::web

namespace vtr::web_host {

// Each request's arena room for its handler: a coroutine handler's frame, which holds the
// fetcher's and the client's coroutines where Clang elides them into it (16 KB measured
// in web_serve_test), plus what a get keeps in the arena (its body up to
// fetch_config::max_body, the Date and Host fields).
inline constexpr std::uint32_t handler_room = 16 * 1024 + web::fetch_config{}.max_body + 512;

// The server's settings on every host: http's defaults, with handler_room.
inline http::server_config server_config() noexcept {
  http::server_config c;
  c.limits.handler_room = handler_room;
  return c;
}

// server_config() for a server of `Handler`: with room for a whole body (limits.max_body)
// in each request's arena when `Handler` pulls one there (a web::router with a body route:
// http::pulling_handler); server_config() itself otherwise, so a host without one compiles
// as before.
template <class Handler>
http::server_config server_config_for() noexcept {
  if constexpr (http::pulling_handler<Handler>) {
    http::server_config c = server_config();
    c.limits.handler_room += static_cast<std::uint32_t>(c.limits.max_body);
    return c;
  } else {
    return server_config();
  }
}

// No host clock (the `Clock` of an application without web::ntp).
struct no_clock {};

// The host clock an application with host options `Options...` is given: the NTP
// service's web::wall_clock with web::ntp (<vtr/web/ntp.hpp>), none otherwise.
template <class... Options>
using clock_for = std::conditional_t<has_option<web::ntp, Options...>, web::wall_clock, no_clock>;

namespace detail {
// The router over `State...`, then `Clock` unless it is no_clock, then `Fetcher` when
// `fetches`.
template <class Api, class Fetcher, bool fetches, class Clock, class... State>
struct router_of {
  using with_clock = std::conditional_t<std::is_same_v<Clock, no_clock>, web::router<Api, State...>,
                                        web::router<Api, State..., Clock>>;
  using with_both =
      std::conditional_t<std::is_same_v<Clock, no_clock>, web::router<Api, State..., Fetcher>,
                         web::router<Api, State..., Clock, Fetcher>>;
  using type = std::conditional_t<fetches, with_both, with_clock>;
};
} // namespace detail

// The application: its state objects, built from `run`'s arguments and kept here, and the
// router over them, with the host's `Clock` (web::wall_clock with web::ntp; no_clock
// otherwise) bound after them, then `Fetcher` when some route of `Api` takes one
// (web::binds_state); otherwise no fetcher is named and `fetcher` may be null. The clock is
// bound whether or not a route takes it: it is the router's Date source. Neither copied
// nor moved: the router refers to the state objects.
template <class Api, class Fetcher, class Clock, class... State>
class application {
public:
  static constexpr bool fetches = web::binds_state<Api, Fetcher>;
  static constexpr bool clocked = !std::is_same_v<Clock, no_clock>;
  using router_type = typename detail::router_of<Api, Fetcher, fetches, Clock, State...>::type;

  // `fetcher` must outlive the application (null when `fetches` is false), and so must
  // `clock` (null without one).
  template <class... Args>
  explicit application(Fetcher* fetcher, Clock* clock, Args&&... args)
      : states_(std::forward<Args>(args)...),
        router_(make(fetcher, clock, std::index_sequence_for<State...>{})) {}
  application(const application&) = delete;
  application& operator=(const application&) = delete;

  [[nodiscard]] router_type& handler() noexcept { return router_; }
  [[nodiscard]] const web::router_stats& stats() const noexcept { return router_.stats(); }
  // The state object of type `T` among the application's, or null: what a host fills in
  // after start (connect_identity, https.hpp).
  template <class T>
  [[nodiscard]] T* state() noexcept {
    if constexpr ((std::is_same_v<T, State> || ...))
      return &std::get<T>(states_);
    else
      return nullptr;
  }

private:
  template <std::size_t... I>
  router_type make(Fetcher* fetcher, Clock* clock, std::index_sequence<I...>) noexcept {
    if constexpr (fetches && clocked)
      return router_type(std::get<I>(states_)..., *clock, *fetcher);
    else if constexpr (fetches) {
      (void)clock;
      return router_type(std::get<I>(states_)..., *fetcher);
    } else if constexpr (clocked) {
      (void)fetcher;
      return router_type(std::get<I>(states_)..., *clock);
    } else {
      (void)fetcher;
      (void)clock;
      return router_type(std::get<I>(states_)...);
    }
  }

  std::tuple<State...> states_; // the application's, for the server's life
  router_type router_;
};

} // namespace vtr::web_host
