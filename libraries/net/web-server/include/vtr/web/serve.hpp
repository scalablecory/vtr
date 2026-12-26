// A web server in your own program (decision 0261, C):
//
//   struct lamp_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
//                                 web::put<"/porch/off", turn_off>> {};
//
//   house home;
//   net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
//
// It says "serving on http://127.0.0.1:8080/" and serves the table (vtr/web/routes.hpp) until
// Ctrl-C. The network and the program's state objects are borrowed, and outlive the call; the
// handlers get them by their types. What else it can be told stands behind them
// (vtr/web/serve_options.hpp), and a token of the program's own, in any order:
//
//   web::serve<lamp_api>(net, home, web::port{80}, web::from_everywhere{}, stop);
//
// Who reaches it. Only programs on this machine, unless `web::from_everywhere` is given (a
// machine without an operating system has no others, so there it is everybody at once). And
// only those that ask for `localhost`, an address, or a name in `web::called`: else any website
// that somebody on this machine opens could read and use the server under a name of its own that
// points here. Such a request is answered with 421, and one that a page of another website sent
// to change something (any method but GET and HEAD) with 403.
//
// How it ends. At `stop`, or the first Ctrl-C where the network hears of it, nobody new is let
// in. A connection without a request is closed at once, and one with a request, from its first
// byte on, gets its answer and is closed then. An events stream has no end of its own and is
// ended. After `web::times::last_answers` (5 s) what is still open is cut off, and each
// handler's stop token says so. Then `serve` returns. It cannot return before the last handler
// has, for that uses the program's state: a handler that waits for something without its token
// holds the end up, and the server says so. A second Ctrl-C ends the program at once.
// Without a console: on Linux the SIGTERM of `kill` and of a service manager is a Ctrl-C, the
// second one too; a Windows service and a board have the program's token alone, and what does
// not listen to it there ends with the process or the power.
//
// What does not end it. A client that is slow, silent, wrong or gone costs its own connection.
// A handler that throws is a 500 for its client and a line for the program's user, with the
// exception's text, which the client does not get. When an accept fails, for want of a
// descriptor or of memory, the server waits, and tries again when a connection has ended or
// after a tenth of a second.
//
// When memory runs out, a request is answered with 503, or its connection closed where not even
// that can be written. When it was the handler that got none, that is a failure of the handler's
// as any other, a 500: the server cannot tell it from a full disk. Nothing panics, nobody is
// kept waiting for memory, and the next request is served if there is some again.
//
// Over https: the option web::https, in a header of its own (vtr/web/https.hpp).
//
// The next step down: http::serve (vtr/http/server.hpp) with a web::router, where the listener,
// the buffers and the limits are the program's.
#pragma once

#include <concepts>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/web/detail/server.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/routes.hpp>
#include <vtr/web/serve_error.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web {

namespace detail {

template <class T>
inline constexpr bool is_stop_token = std::same_as<std::remove_cvref_t<T>, io::cancel_token>;
template <class Option>
void take_names(serving&, const Option&) noexcept {}
template <std::size_t N>
void take_names(serving& all, const called<N>& option) noexcept {
  all.names = option.names;
}
template <class Option>
void look_at_names(const Option&) noexcept {}
template <std::size_t N>
void look_at_names(const called<N>& option) {
  check_names(option.names);
}
template <class T>
inline constexpr bool is_tells = false;
template <class T>
inline constexpr bool is_tells<tells<T>> = true;

// What serve was given, apart: the state objects by reference, the rest by value.
template <class Arg>
auto as_state(std::remove_reference_t<Arg>& given) noexcept {
  if constexpr (serve_option<Arg> || is_stop_token<Arg>)
    return std::tuple<>();
  else
    return std::tuple<std::remove_reference_t<Arg>&>(given);
}
template <class Arg>
auto as_option(Arg&& given) {
  if constexpr (serve_option<Arg> || is_stop_token<Arg>)
    return std::tuple<std::remove_cvref_t<Arg>>(std::forward<Arg>(given));
  else
    return std::tuple<>();
}

// The option of this type among those given, or its default.
template <class Option, class... Given>
Option option_of(const std::tuple<Given...>& given) {
  if constexpr ((std::same_as<Option, Given> || ...))
    return std::get<Option>(given);
  else
    return Option{};
}

// The options of a call, whose tuple stays where it is while the server runs.
template <class... Option>
struct told_by {
  // web::tells's function, or the network's console.
  static auto make(std::tuple<Option...>& options) {
    if constexpr ((is_tells<Option> || ...))
      return std::apply(
          [](auto&... each) {
            return std::get<0>(std::tuple_cat([](auto& one) {
              if constexpr (is_tells<std::remove_cvref_t<decltype(one)>>)
                return std::make_tuple(one);
              else
                return std::tuple<>();
            }(each)...));
          },
          options);
    else
      return tells_network{};
  }
};

// The option that says how connections are secured (web::https), or that none is.
inline constexpr not_secured nothing_secures;
template <class Option>
concept secures = requires { typename Option::secured_by; };
template <class... Option>
const auto& secured_with(const std::tuple<Option...>& options) noexcept {
  static_assert((0 + ... + (secures<Option> ? 1 : 0)) <= 1, "web::serve: web::https once");
  constexpr std::size_t at = [] {
    std::size_t index = 0;
    (void)((secures<Option> ? false : (++index, true)) && ...);
    return index;
  }();
  if constexpr (at == sizeof...(Option))
    return nothing_secures;
  else
    return std::get<at>(options);
}

template <class Api, net::network Network, class... State, class... Option>
task<void> serve_until_stopped(Network& net, std::tuple<State&...> state,
                               std::tuple<Option...> options) {
  constexpr bool everybody = (std::same_as<Option, from_everywhere> || ...);
  alloc::arena_memory* arenas = nullptr;
  if constexpr ((std::same_as<Option, arenas_from> || ...))
    arenas = &std::get<arenas_from>(options).memory;
  // The network's time comes last: the router takes the first date source that it finds.
  using date =
      std::conditional_t<knows_time<Network>, std::tuple<date_from<Network>>, std::tuple<>>;
  date today = [&] {
    if constexpr (knows_time<Network>)
      return date(date_from<Network>{&net});
    else
      return date();
  }();
  const auto all =
      std::tuple_cat(state, std::apply([](auto&... one) { return std::tie(one...); }, today));
  auto app = std::apply([]<class... S>(S&... each) { return router<Api, S...>(each...); }, all);

  const auto& security = secured_with(options);
  using security_type = typename std::remove_cvref_t<decltype(security)>::secured_by;
  if constexpr (std::same_as<security_type, in_the_clear>) // a certificate's names have more rules
    std::apply([](const auto&... each) { (look_at_names(each), ...); }, options);
  server<Network, decltype(app), decltype(told_by<Option...>::make(options)), security_type> it(
      net, app, told_by<Option...>::make(options), security, option_of<port>(options).number,
      everybody, option_of<limits>(options), option_of<times>(options), arenas);
  serving& all_of_it = it.all();
  std::apply([&all_of_it](const auto&... each) { (take_names(all_of_it, each), ...); }, options);
  co_await it.run(option_of<io::cancel_token>(options));
}

} // namespace detail

// Serves `Api` until it is stopped (the header comment). `args` are the program's state objects, as
// they stand (`home`, not a copy), options, and at most one token. Throws, before it serves:
// state_conflict (serve_error::port_taken, port_refused); invalid_argument (bad_limits, bad_times,
// no_name); what the network's `listen` throws; out_of_space.
template <class Api, net::network Network, class... Args>
task<void> serve(Network& net, Args&&... args) {
  static_assert(
      ((serve_option<Args> || detail::is_stop_token<Args> || std::is_lvalue_reference_v<Args>) &&
       ...),
      "web::serve: a state object is used while the server runs, so it is given by its "
      "name (home) and not made in the call or moved into it");
  static_assert((0 + ... + (detail::is_stop_token<Args> ? 1 : 0)) <= 1,
                "web::serve: one stop token; join two of them with io::linked_cancel_source");
  auto state = std::tuple_cat(detail::as_state<Args>(args)...);
  return detail::serve_until_stopped<Api>(
      net, state, std::tuple_cat(detail::as_option<Args>(std::forward<Args>(args))...));
}

} // namespace vtr::web
