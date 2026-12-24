// What every web host (linux, uefi, sim: platforms/web-host/README.md) shares behind
// `web::run<Api>(state...)`: the application's state objects kept for the server's life,
// the router over them, the server's settings, the NTP clock bound only with web::ntp, the
// host view bound only with web::stability or web::metrics, and the fetcher bound only when
// the table takes one. A host supplies the I/O (a listener, sockets, timers, a resolver's
// server) and calls these; the application file sees none of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/web/cause.hpp>
#include <vtr/web/fetch.hpp>
#include <vtr/web/host_view.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web_host/limits.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {
struct ntp;       // <vtr/web_host/ntp_option.hpp>
class wall_clock; // <vtr/web/wall_clock.hpp>
} // namespace vtr::web

namespace vtr::web_host {

// The server's settings on every host: http's defaults. A request's arena has no ceiling
// (decision 0114): it takes pages from the host's arena_pages pool as its head, its
// handler's coroutine frame and a pulled body need them, bounded by the limits.
inline http::server_config server_config() noexcept { return http::server_config{}; }

// No host clock (the `Clock` of an application without web::ntp).
struct no_clock {};

// No fetcher dependency in an application whose routes never bind one.
struct no_fetcher {};

// The host clock an application with host options `Options...` is given: the NTP
// service's web::wall_clock with web::ntp (<vtr/web/ntp.hpp>), none otherwise.
template <class... Options>
using clock_for = std::conditional_t<has_option<web::ntp, Options...>, web::wall_clock, no_clock>;

namespace detail {
template <class... T>
struct type_list {};
template <class... Lists>
struct concat;
template <class... A>
struct concat<type_list<A...>> {
  using type = type_list<A...>;
};
template <class... A, class... B, class... Rest>
struct concat<type_list<A...>, type_list<B...>, Rest...> {
  using type = typename concat<type_list<A..., B...>, Rest...>::type;
};
// `T` as a one-type list when `bound`, else the empty list.
template <bool bound, class T>
using bound_if = std::conditional_t<bound, type_list<T>, type_list<>>;
// The router over the types of a type_list.
template <class Api, class List>
struct router_over;
template <class Api, class... Bound>
struct router_over<Api, type_list<Bound...>> {
  using type = web::router<Api, Bound...>;
};
} // namespace detail

// The application: its state objects, built from `run`'s arguments and kept here, and the
// router over them, with the host's `Clock` (web::wall_clock with web::ntp; no_clock
// otherwise) bound after them, then the host's `View` (web::host_view with web::stability
// or web::metrics, kept here; no_view otherwise: view_for), then `Fetcher` when some route
// of `Api` takes one (web::binds_state); otherwise no fetcher is named and `fetcher` may be
// null. The clock is bound whether or not a route takes it: it is the router's Date
// source. Neither copied nor moved: the router refers to the state objects and the view.
template <class Api, class Fetcher, class Clock, class View, class... State>
class application_state {
public:
  using fetcher_type = Fetcher;
  static constexpr bool fetches = web::binds_state<Api, Fetcher>;
  static constexpr bool clocked = !std::is_same_v<Clock, no_clock>;
  static constexpr bool viewed = !std::is_same_v<View, no_view>;
  // Some route takes a web::cause: the router is given the cause_source the request wrapper
  // sets for each call (request_log.hpp).
  static constexpr bool caused = web::binds_cause<Api>;
  using router_type = typename detail::router_over<
      Api, typename detail::concat<detail::type_list<State...>, detail::bound_if<clocked, Clock>,
                                   detail::bound_if<viewed, View>, detail::bound_if<fetches, Fetcher>,
                                   detail::bound_if<caused, web::cause_source>>::type>::type;

  // `fetcher` must outlive the application (null when `fetches` is false), and so must
  // `clock` (null without one).
  template <class... Args>
  explicit application_state(Fetcher* fetcher, Clock* clock, Args&&... args)
      : states_(std::forward<Args>(args)...),
        router_(make(fetcher, clock, std::index_sequence_for<State...>{})) {}
  application_state(const application_state&) = delete;
  application_state& operator=(const application_state&) = delete;

  [[nodiscard]] router_type& handler() noexcept { return router_; }
  [[nodiscard]] const web::router_stats& stats() const noexcept { return router_.stats(); }
  // The host view the router reads (with web::stability or web::metrics): the host sets
  // its hooks once its parts are built.
  [[nodiscard]] View& view() noexcept
    requires viewed
  {
    return view_;
  }
  // The cause the router gives a handler's web::cause, or null when no route takes one.
  [[nodiscard]] web::cause_source* causes() noexcept {
    if constexpr (caused)
      return &causes_;
    else
      return nullptr;
  }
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
    return std::apply([](auto&... bound) { return router_type(bound...); },
                      std::tuple_cat(std::tie(std::get<I>(states_)...), clocks(clock), views(),
                                     fetchers(fetcher), cause_sources()));
  }
  auto cause_sources() noexcept {
    if constexpr (caused)
      return std::tie(causes_);
    else
      return std::tuple<>{};
  }
  static auto clocks(Clock* clock) noexcept {
    if constexpr (clocked)
      return std::tie(*clock);
    else {
      (void)clock;
      return std::tuple<>{};
    }
  }
  auto views() noexcept {
    if constexpr (viewed)
      return std::tie(view_);
    else
      return std::tuple<>{};
  }
  static auto fetchers(Fetcher* fetcher) noexcept {
    if constexpr (fetches)
      return std::tie(*fetcher);
    else {
      (void)fetcher;
      return std::tuple<>{};
    }
  }

  std::tuple<State...> states_; // the application's, for the server's life
  // The host view (with web::stability or web::metrics), built before the router that
  // refers to it; the host sets its hooks.
  [[no_unique_address]] View view_{};
  struct no_causes {};
  // With a route that takes web::cause: what the router gives it, which the request wrapper
  // sets for each call (built before the router that refers to it).
  [[no_unique_address]] std::conditional_t<caused, web::cause_source, no_causes> causes_{};
  router_type router_;
};

// Remove the concrete fetcher type before forming an unselected application's ABI.
template <class Api, class Fetcher, class Clock, class View, class... State>
using application =
    application_state<Api, std::conditional_t<web::binds_state<Api, Fetcher>, Fetcher, no_fetcher>,
                      Clock, View, State...>;

// The fetcher type a host's application binds (the README, "Fetching"): `Fetcher6` (the
// host's web::fetcher6, asking AAAA and A over either family) when a route of `Api` takes
// it, else `Fetcher` (web::fetcher, IPv4 alone). `V6`: the set has web::ipv6. A route that
// takes `Fetcher6` without web::ipv6 is refused (its dual-stack sockets need the stack's
// IPv6), and one that takes `Fetcher` with it (its lookups would ask A alone), unless the
// host's two names are one type (Linux).
template <class Api, class Fetcher, class Fetcher6, bool V6>
struct fetcher_of_set {
  static_assert(V6 || !web::binds_state<Api, Fetcher6> || std::is_same_v<Fetcher, Fetcher6>,
                "web::fetcher6 needs web::ipv6 in the same set");
  static_assert(!V6 || !web::binds_state<Api, Fetcher> || std::is_same_v<Fetcher, Fetcher6>,
                "with web::ipv6 a handler takes web::fetcher6, which asks AAAA too");
  using type = std::conditional_t<web::binds_state<Api, Fetcher6>, Fetcher6, Fetcher>;
};

} // namespace vtr::web_host
