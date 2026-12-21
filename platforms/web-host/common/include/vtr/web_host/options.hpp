// Host options (decision 0104): what an application passes to `web::run<Api>(...)` beside its
// state to ask the host for a service beyond the route table on its HTTP port. An option is
// recognized by its type (the `web::host_option` concept: a type with a static
// `web_host::option_needs needs`), so `run` takes any set of options, in any order and
// anywhere among the state arguments, each at most once; every other argument is state.
// The options (each type is declared by the header that also brings its part, but
// test_services, which is here):
//
//   web::https{}                    <vtr/web/https.hpp>          the table on HTTPS too
//   web::https{.credentials = ...}                               the same, given credentials
//   web::mdns("vtr")                <vtr/web/mdns.hpp>           mDNS for vtr.local, DNS-SD
//   web::test_services{}            <vtr/web/test_services.hpp>  TCP discard and chargen
//   web::event_log{}                <vtr/web/log.hpp>            the host's events logged
//   web::ntp("pool.ntp.org")        <vtr/web/ntp.hpp>            the time from NTP
//   web::ipv6{}                     <vtr/web/ipv6.hpp>           dual stack: SLAAC, DHCPv6
//   web::connection_limit{N}        here                         N connections at once
//   web::buffer_waits{}             <vtr/web/buffer_waits.hpp>   wait when memory is out
//
// An application includes an option's header only when it passes the option, and each
// header brings in its host's part for it (<vtr/web_host/host_*.hpp>, one per host), so an
// application that passes none links none of its code (the footprint gates of
// examples/hello-web and examples/web-app). On a host with the native stack (UEFI, the
// twin), the stack's connection table holds the connection limit plus each option's own
// connections, and its other tables the host's own plus each option's `needs`
// (stack_limits_for), so an option's sockets always bind.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/web_host/limits.hpp>

namespace vtr::web_host {

// What an option adds to the native stack's tables (net::stack_limits): its own TCP
// listeners and UDP sockets, the TCP connection slots its services hold at once, its
// refusals closing included, and IPv6 interface addresses (web::ipv6: the stack has IPv6
// only when some option asks for addresses).
struct option_needs {
  unsigned connections = 0;
  unsigned listeners = 0;
  unsigned udp_sockets = 0;
  unsigned ipv6_addresses = 0;
};

// `base` (a net::stack_limits) with `needs` added to its TCP connections, listeners, UDP
// sockets and IPv6 addresses: a native-stack host's tables for its options.
template <class Limits>
constexpr Limits with_needs(Limits base, option_needs needs) noexcept {
  base.connections += needs.connections;
  base.listeners += needs.listeners;
  base.udp_sockets += needs.udp_sockets;
  base.ipv6_addresses += needs.ipv6_addresses;
  return base;
}

// Discard and chargen sessions served at once, per service (web::test_services).
inline constexpr unsigned bulk_sessions = 2;

} // namespace vtr::web_host

namespace vtr::web {

// An option to `run` (the header comment): a type naming what it adds to the host's stack.
template <class T>
concept host_option = requires {
  { std::remove_cvref_t<T>::needs } -> std::convertible_to<web_host::option_needs>;
};

// An application's request for the bulk test services: TCP discard (RFC 863, port 9) and
// character generator (RFC 864, port 19), web_host::bulk_sessions sessions each, for
// interoperability, impairment and throughput tests. Not for a shipped image.
struct test_services {
  // Two listeners; each service's sessions, and one connection refused and closing per
  // listener, on connection slots of their own (the HTTP budget is not shared).
  static constexpr web_host::option_needs needs{.connections = 2 * web_host::bulk_sessions + 2,
                                                .listeners = 2};
};

// An application's connection limit (decision 0113 item 15): the connections the host
// serves at once, over HTTP and HTTPS together (a further one gets 503, or on the TLS port
// is closed); absent, web_host::default_connection_limit. A run-time value with no ceiling
// of its own: on a host with the native stack the TCP connection table holds this many
// besides the options' own, and memory is taken as connections come (pools grow on
// demand); the UEFI host prints what it implies at worst at boot. 1 or more: `run` panics
// on 0.
struct connection_limit {
  unsigned connections; // no default: a limit is given whole
  // Nothing of its own: the limit sizes the host's connections (stack_limits_for).
  static constexpr web_host::option_needs needs{};
};

} // namespace vtr::web

namespace vtr::web_host {

// How many of `Ts` are `Option` (cv and reference ignored).
template <class Option, class... Ts>
inline constexpr std::size_t count_option =
    (std::size_t{std::is_same_v<std::remove_cvref_t<Ts>, Option>} + ... + 0);

// Whether `Option` is among `Options`.
template <class Option, class... Options>
inline constexpr bool has_option = count_option<Option, Options...> != 0;

// Whether `O` is an event-log option (web::event_log_at, <vtr/web_host/event_log.hpp>),
// found by its `logs_events` flag so a host names no `log` type before an application
// asks for the log.
template <class O>
concept event_log_option = requires { requires std::remove_cvref_t<O>::logs_events; };

namespace detail {
template <class... Options>
struct first_event_log {
  using type = void;
};
template <class O, class... Rest>
struct first_event_log<O, Rest...> {
  using type = std::conditional_t<event_log_option<O>, std::remove_cvref_t<O>,
                                  typename first_event_log<Rest...>::type>;
};
} // namespace detail

// The event-log option among `Options`, or void when there is none.
template <class... Options>
using event_log_of = typename detail::first_event_log<Options...>::type;

// Whether `O` is an HTTPS option (web::https<Credentials>, <vtr/web_host/https.hpp>), found
// by its `serves_https` flag so a host names neither the template nor its credentials type
// before an application asks for HTTPS.
template <class O>
concept https_option = requires { requires std::remove_cvref_t<O>::serves_https; };

namespace detail {
template <class... Options>
struct first_https {
  using type = void;
};
template <class O, class... Rest>
struct first_https<O, Rest...> {
  using type = std::conditional_t<https_option<O>, std::remove_cvref_t<O>,
                                  typename first_https<Rest...>::type>;
};
} // namespace detail

// The HTTPS option among `Options` (its type says whether credentials were given), or void
// when there is none.
template <class... Options>
using https_of = typename detail::first_https<Options...>::type;

// Whether `Https` (https_of's result: an HTTPS option, or void) makes the host's own
// self-signed certificate, which then follows the mDNS name (name_watch, mdns_reports.hpp).
template <class Https>
inline constexpr bool makes_identity = false;
template <https_option Https>
inline constexpr bool makes_identity<Https> = Https::self_signed;

// Whether `O` is the option to wait for HTTP buffers (web::buffer_waits<Pages>,
// <vtr/web_host/buffer_waits_option.hpp>), found by its `waits_for_buffers` flag so a host
// names no buffer source before an application asks for one.
template <class O>
concept buffer_waits_option = requires { requires std::remove_cvref_t<O>::waits_for_buffers; };

namespace detail {
template <class... Options>
struct first_buffer_waits {
  using type = void;
};
template <class O, class... Rest>
struct first_buffer_waits<O, Rest...> {
  using type = std::conditional_t<buffer_waits_option<O>, std::remove_cvref_t<O>,
                                  typename first_buffer_waits<Rest...>::type>;
};
// `Listener` with the option's sources, or itself for void.
template <class Waits, class Listener>
struct carried_listener {
  using type = typename Waits::buffers_type::template listener_type<Listener>;
};
template <class Listener>
struct carried_listener<void, Listener> {
  using type = Listener;
};
} // namespace detail

// The web::buffer_waits among `Options`, or void when there is none; and the listener
// type a server is over with it (`Listener` itself for void).
template <class... Options>
using buffer_waits_of = typename detail::first_buffer_waits<Options...>::type;
template <class Waits, class Listener>
using carried_listener = typename detail::carried_listener<Waits, Listener>::type;

// The options' needs, summed.
template <class... Options>
inline constexpr option_needs needs_of{
    .connections = (0u + ... + std::remove_cvref_t<Options>::needs.connections),
    .listeners = (0u + ... + std::remove_cvref_t<Options>::needs.listeners),
    .udp_sockets = (0u + ... + std::remove_cvref_t<Options>::needs.udp_sockets),
    .ipv6_addresses = (0u + ... + std::remove_cvref_t<Options>::needs.ipv6_addresses)};

// The connection limit among `options` (std::tuple<const Options&...>, as split_options
// gives them): web::connection_limit's, or default_connection_limit without one. Panics on
// a limit of 0 (no connection could be served).
template <class... Options>
unsigned connection_limit_of(std::tuple<const Options&...> options) noexcept {
  if constexpr (has_option<web::connection_limit, Options...>) {
    const unsigned connections = std::get<const web::connection_limit&>(options).connections;
    if (connections == 0)
      vtr::panic("web::connection_limit: 0 connections");
    return connections;
  } else {
    (void)options;
    return default_connection_limit;
  }
}

// A native stack's limits for a host serving `connections` at once with the options
// `Options...` (a net::stack_limits `base`, the host's own): its TCP connections the limit
// and the options' own, its listeners, UDP sockets and IPv6 addresses the base's and the
// options' (with_needs).
template <class... Options, class Limits>
constexpr Limits stack_limits_for(Limits base, unsigned connections) noexcept {
  base.connections = connections;
  return with_needs(base, needs_of<Options...>);
}

namespace detail {

// The positions in `Args` whose host_option-ness is `Want`, as an array.
template <bool Want, class... Args>
consteval auto positions() {
  constexpr std::array<bool, sizeof...(Args)> option{web::host_option<Args>...};
  constexpr std::size_t count = (std::size_t{web::host_option<Args> == Want} + ... + 0);
  std::array<std::size_t, count> out{};
  std::size_t next = 0;
  for (std::size_t i = 0; i < option.size(); ++i)
    if (option[i] == Want)
      out[next++] = i;
  return out;
}

template <auto Positions, std::size_t... I>
std::index_sequence<Positions[I]...> sequence_of(std::index_sequence<I...>);

template <bool Want, class... Args>
using positions_of = decltype(sequence_of<positions<Want, Args...>()>(
    std::make_index_sequence<positions<Want, Args...>().size()>{}));

template <class F, std::size_t... O, std::size_t... S, class Tuple>
decltype(auto) call_split(F&& fn, std::index_sequence<O...>, std::index_sequence<S...>,
                          Tuple&& all) {
  using plain = std::remove_cvref_t<Tuple>;
  return std::forward<F>(fn)(
      std::tuple<const std::remove_cvref_t<std::tuple_element_t<O, plain>>&...>(
          std::get<O>(all)...),
      std::get<S>(std::move(all))...);
}

} // namespace detail

// Calls `fn(options, state...)`: `options` a std::tuple of const references to the
// arguments that are host options, in their order, and `state` the others, forwarded as
// given. Each option type may appear once. A host's `run` passes a generic lambda,
// `[]<class... O, class... S>(std::tuple<const O&...> options, S&&... state)`.
template <class F, class... Args>
decltype(auto) split_options(F&& fn, Args&&... args) {
  static_assert(
      ((!web::host_option<Args> || count_option<std::remove_cvref_t<Args>, Args...> == 1) && ...),
      "web::run: each host option is passed at most once");
  return detail::call_split(std::forward<F>(fn), detail::positions_of<true, Args...>{},
                            detail::positions_of<false, Args...>{},
                            std::forward_as_tuple(std::forward<Args>(args)...));
}

} // namespace vtr::web_host
