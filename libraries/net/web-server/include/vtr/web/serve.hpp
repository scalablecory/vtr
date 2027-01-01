// A web server in your own program (decision 0261, C):
//
//   struct lamp_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
//                                 web::put<"/porch/off", turn_off>> {};
//
//   house home;
//   net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
//
// It says "serving on http://127.0.0.1:8080/porch" and serves the table (vtr/web/routes.hpp) until
// Ctrl-C. The network and the program's state objects are borrowed, and outlive the call; the
// handlers get them by their types. What else it can be told stands behind them
// (vtr/web/serve_options.hpp), and a token of the program's own, in any order:
//
//   web::serve<lamp_api>(net, home, web::port{80}, web::from_everywhere{}, stop);
//
// The front page. Who types the address and nothing behind it asks for "/". A table that takes no
// GET or HEAD there is served with one more route, which leads to its first page (302): the first
// GET without a parameter, a predicate, a stream and a web::filter before it, "/porch" here. The
// line above has the address of that page. With a "/" of its own, a "/{name...}", or no such page,
// a table is served as it is.
//
// Who reaches it. Only programs on this machine, unless `web::from_everywhere` is given, or
// `web::at` with an address that others reach, which then counts as the same in what follows (a
// machine without an operating system has no others, so there it is everybody at once). And
// only those that ask for `localhost`, an address, or a name in `web::called`: else any website
// that somebody on this machine opens could read and use the server under a name of its own that
// points here. Such a request is answered with 421. With `web::from_everywhere` every name is
// answered, for the server cannot know its own; with `web::found_as` it does, and refuses those of
// websites in the same way. With and without it, a request to change something
// (any method but GET and HEAD) that a page of another website sent is answered with 403. Its own
// pages are, for this machine alone, all of this machine; with `web::from_everywhere` those of the
// host and the port that the request asks for; and always those of a name in `web::called`, at any
// port. So a server behind a proxy at another port is told its name.
//
// How it ends. At `stop`, or the first Ctrl-C where the network hears of it, nobody new is let in.
// On every core, `stop` ends the server on its own core, and net.core().end_all() on all. A
// connection without a request is closed at once, and one with a request, from its first byte on,
// gets its answer and is closed then. An events stream has no end of its own and is ended. After
// `web::times::last_answers` (5 s) what is still open is cut off, and each handler's stop token
// says so. Then `serve` returns. It cannot return before the last handler has, for that uses the
// program's state: a handler that waits for something without its token holds the end up, and the
// server says so. A second Ctrl-C ends the program at once. Without a console: on Linux the SIGTERM
// of `kill` and of a service manager is a Ctrl-C, the second one too; a Windows service and a board
// have the program's token alone, and what does not listen to it there ends with the process or the
// power.
//
// What does not end it. A client that is slow, silent, wrong or gone costs its own connection.
// A handler that throws is a 500 for its client and a line for the program's user, with the
// exception's text, which the client does not get. When an accept fails, for want of a
// descriptor or of memory, the server goes on with the connections that it has, says so in a line
// for the user, once an hour, and tries again every tenth of a second. Who knocks meanwhile waits
// in the system's queue.
//
// When memory runs out, a request is answered with 503, or its connection closed where not even
// that can be written. When it was the handler that got none, that is a failure of the handler's
// as any other, a 500: the server cannot tell it from a full disk. Nothing panics, nobody is
// kept waiting for memory, and the next request is served if there is some again.
//
// Over https: the option web::https, in a header of its own (vtr/web/https.hpp). A name for the
// others at home, http://lamp.local: web::found_as, likewise (vtr/web/found_as.hpp). A password
// for everybody: web::password (vtr/web/password.hpp).
//
// On every core. With net::run_on_every_core in the place of net::run (decision 0289, items 16 to
// 18) each core makes the same call, and together they are one server: one line, one certificate,
// one password, one name, and web::limits that count for all. The state objects of handlers and
// filters are then the cores' together, and stand behind the program in that call: a
// sync::guarded<house>, a const object, or a net::one_each<shop>, of which each core has its own.
// One that the program makes itself is refused, by the compiler where it can see it and else at
// the start.
//
// The next step down: http::serve (vtr/http/server.hpp) with a web::router, where the listener,
// the buffers and the limits are the program's.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/web/cores_error.hpp>
#include <vtr/web/detail/called.hpp>
#include <vtr/web/detail/front_page.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/server.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/routes.hpp>
#include <vtr/web/serve_error.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web {

namespace detail {

template <class T>
inline constexpr bool is_stop_token = std::same_as<std::remove_cvref_t<T>, io::cancel_token>;
template <class T>
inline constexpr std::size_t names_told = 0;
template <std::size_t N>
inline constexpr std::size_t names_told<called<N>> = N;
template <class T>
inline constexpr bool is_called_option = false;
template <std::size_t N>
inline constexpr bool is_called_option<called<N>> = true;
// The names of the option web::called, whose texts lie in `options`.
template <class... Option>
auto names_in(const std::tuple<Option...>& options) noexcept {
  std::array<std::string_view, (0 + ... + names_told<Option>)> names;
  std::apply(
      [&](const auto&... each) {
        [[maybe_unused]] const auto take = [&names]<class One>(const One& option) {
          if constexpr (is_called_option<One>)
            for (std::size_t i = 0; i < names.size(); ++i)
              names[i] = option.names[i].view();
        };
        (take(each), ...);
      },
      options);
  return names;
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

// Whether the server gives an object of the program's to anybody: to a handler, or to the router,
// for the date, or for the page of a failure or of a refusal (the router says what is wrong with
// one that only looks like the last).
template <class Api, class State>
inline constexpr bool is_used =
    binds_state<Api, State> || date_source<State> || error_handler<State> ||
    std::same_as<State, cause_source> || refusal_handler<State> || refusal_handler_in_vain<State>;
template <class Option>
concept secures = requires { typename Option::secured_by; };
template <class Option>
concept guards = requires { typename Option::guarded_by; };
// Which option it is, whatever is in it: two of one kind are one too many.
template <class T>
struct option_kind {
  using type = T;
};
template <std::size_t N>
struct option_kind<called<N>> {
  using type = called<0>;
};
template <class T>
struct option_kind<tells<T>> {
  using type = tells<void (*)(std::string_view) noexcept>;
};
template <secures T>
struct option_kind<T> {
  using type = not_secured;
};
template <guards T>
struct option_kind<T> {
  using type = not_guarded;
};
template <class One, class... Arg>
inline constexpr unsigned times_there =
    (0U + ... +
     (std::same_as<typename option_kind<One>::type,
                   typename option_kind<std::remove_cvref_t<Arg>>::type>
          ? 1U
          : 0U));
template <class... Arg>
consteval bool options_once() noexcept {
  return ((!serve_option<Arg> || times_there<std::remove_cvref_t<Arg>, Arg...> == 1) && ...);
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
template <class... Option>
const auto& secured_with(const std::tuple<Option...>& options) noexcept {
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

// What secures the connections (`Secured`), with the versions of HTTP that options add (web::h2,
// web::h3).
template <class Option>
concept adds_version = requires { typename Option::template speaks_too<not_secured>; };
template <class Secured, class... Option>
struct with_versions {
  using type = Secured;
};
template <class Secured, class First, class... Option>
struct with_versions<Secured, First, Option...> : with_versions<Secured, Option...> {};
template <class Secured, adds_version First, class... Option>
struct with_versions<Secured, First, Option...>
    : with_versions<typename First::template speaks_too<Secured>, Option...> {};

// The same of the name under .local (web::found_as).
template <class Option>
concept names_server = std::same_as<Option, not_named> || requires {
  typename Option::template name_on<int>;
  requires serve_option<Option>;
};
inline constexpr not_named has_no_name;
template <class... Option>
const auto& named_with(const std::tuple<Option...>& options) noexcept {
  constexpr std::size_t at = [] {
    std::size_t index = 0;
    (void)((names_server<Option> ? false : (++index, true)) && ...);
    return index;
  }();
  if constexpr (at == sizeof...(Option))
    return has_no_name;
  else
    return std::get<at>(options);
}

// The same of the password (web::password). By value: without one nothing is handed on.
template <class Option>
struct guarding {
  using guarded_by = typename Option::guarded_by;
  const decltype(Option::kept)& kept;
};
template <class... Option>
auto guarded_with(const std::tuple<Option...>& options) noexcept {
  constexpr std::size_t at = [] {
    std::size_t index = 0;
    (void)((guards<Option> ? false : (++index, true)) && ...);
    return index;
  }();
  if constexpr (at == sizeof...(Option))
    return not_guarded{};
  else
    return guarding<std::tuple_element_t<at, std::tuple<Option...>>>{std::get<at>(options).kept};
}
// Whether the options have a password that others on the network could read on its way, and do
// not say that this is good enough.
template <class Network, class... Arg>
consteval bool password_in_the_open() noexcept {
  [[maybe_unused]] const auto unsaid = []<class T>() { // (GCC warns where there is no Arg)
    if constexpr (guards<T>)
      return !T::in_the_open;
    else
      return false;
  };
  const bool everybody = !has_loopback<Network>() ||
                         ((std::same_as<Arg, from_everywhere> || std::same_as<Arg, at>) || ...);
  return everybody && !(secures<Arg> || ...) && (unsaid.template operator()<Arg>() || ...);
}

template <class Option, class... Arg>
inline constexpr bool has_option = (std::same_as<Option, std::remove_cvref_t<Arg>> || ...);

// Where it listens: web::at, or a usual_place of the other two options.
template <class... Option>
auto place_in(const std::tuple<Option...>& options) noexcept {
  if constexpr (has_option<web::at, Option...>)
    return std::get<web::at>(options);
  else
    return usual_place{.port = option_of<port>(options).number,
                       .everybody = has_option<from_everywhere, Option...>};
}

// Whether the program, which runs on every core, has made this object on each of them, or it is a
// global one without a guard, as its type and the call of net::run_on_every_core show.
template <class Network, class State>
inline constexpr bool made_on_each_core = false;
template <class Network, class State>
  requires requires { Network::template is_no_argument<State>; }
inline constexpr bool made_on_each_core<Network, State> =
    Network::template is_no_argument<State> && !std::same_as<State, cause_source>;
// The same where only the start shows it, of an object that somebody changes: a line names its
// type. Throws: invalid_argument (made_on_each).
template <class Network, class Told, class State>
void check_argument(Network& net, Told told, State& object) {
  if constexpr (!std::is_const_v<State> && !std::same_as<State, cause_source>) {
    if (net.core().is_argument(__builtin_addressof(object)))
      return;
    if (net.core().tells_mistake())
      tell_from_core(net, told, made_on_each_line(text_of_type<State>.data()).view());
    raise<invalid_argument>(cores_error::made_on_each);
  }
}

template <class Api, net::network Network, class... State, class... Option>
task<void> serve_until_stopped(Network& net, std::tuple<State&...> state,
                               std::tuple<Option...> options) {
  alloc::arena_memory* arenas = nullptr;
  if constexpr ((std::same_as<Option, arenas_from> || ...))
    arenas = &std::get<arenas_from>(options).memory;
  if constexpr (has_cores<Network>) {
    const auto told = told_by<Option...>::make(options);
    std::apply([&](State&... each) { (check_argument(net, told, each), ...); }, state);
    if constexpr ((std::same_as<Option, arenas_from> || ...))
      check_argument(net, told, *arenas);
  }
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
  auto app = std::apply(
      []<class... S>(S&... each) { return router<served_table<Api>, S...>(each...); }, all);

  const auto& security = secured_with(options);
  using security_type =
      typename with_versions<typename std::remove_cvref_t<decltype(security)>::secured_by,
                             Option...>::type;
  const auto names = names_in(options);
  constexpr bool is_secured = !std::derived_from<security_type, in_the_clear>;
  if constexpr (names.size() != 0 && !is_secured)
    check_names(names); // a certificate's names have more rules
  const auto& name = named_with(options);
  using name_type = typename std::remove_cvref_t<decltype(name)>::template name_on<Network>;
  using guard_type = typename decltype(guarded_with(options))::guarded_by;
  server<Network, decltype(app), decltype(told_by<Option...>::make(options)), security_type,
         name_type, guard_type, decltype(place_in(options))>
      it(net, app, told_by<Option...>::make(options), security, name, guarded_with(options),
         place_in(options), opened_at<Api>(), option_of<limits>(options), option_of<times>(options),
         arenas);
  if constexpr (names.size() != 0) {
    it.all().names = names;
    it.all().is_among = is_among;
  }
  // The certificate is for the names under .local too, as the last of them (detail/server.hpp).
  if constexpr (!std::same_as<name_type, without_name> && is_secured) {
    using local_type = typename name_type::certified;
    const local_type local(name.whole());
    std::array<std::string_view, names.size() + local_type::count> with_local;
    std::ranges::copy(names, with_local.begin());
    std::ranges::copy(local.all, with_local.begin() + names.size());
    it.all().names = with_local;
    co_await it.run(option_of<io::cancel_token>(options));
  } else {
    co_await it.run(option_of<io::cancel_token>(options));
  }
}

} // namespace detail

// Serves `Api` until it is stopped (the header comment). `args` are the program's state objects, as
// they stand (`home`, not a copy), options, and at most one token. Throws, before it serves:
// state_conflict (serve_error::port_taken, port_refused, no_such_address); invalid_argument
// (bad_limits, bad_times, no_name, and an mdns::text_error for web::found_as); what the network's
// `listen` throws; out_of_space.
template <class Api, net::network Network, class... Args>
task<void> serve(Network& net, Args&&... args) {
  static_assert(
      ((serve_option<Args> || detail::is_stop_token<Args> || std::is_lvalue_reference_v<Args>) &&
       ...),
      "web::serve: a state object is used while the server runs, so it is given by its "
      "name (home) and not made in the call or moved into it");
  static_assert((0 + ... + (detail::is_stop_token<Args> ? 1 : 0)) <= 1,
                "web::serve: one stop token; join two of them with io::linked_cancel_source");
  static_assert(detail::options_once<Args...>(),
                "web::serve: an option is there twice; give all limits in one web::limits, and all "
                "names in one web::called");
  static_assert(((serve_option<Args> || detail::is_stop_token<Args> ||
                  detail::is_used<Api, std::remove_reference_t<Args>>) &&
                 ...),
                "web::serve: no handler takes this object (its type is among the template "
                "arguments above): it is no option of vtr/web/serve_options.hpp, and no handler of "
                "the table has a parameter for it. To end the server give the token, "
                "stop.token()");
  static_assert(!detail::has_option<at, Args...> || !detail::has_option<port, Args...>,
                "web::serve: web::at has the port already; leave web::port out");
  static_assert(!detail::has_option<at, Args...> || !detail::has_option<from_everywhere, Args...>,
                "web::serve: web::at names one address, and web::from_everywhere stands for all of "
                "them; for all, give web::from_everywhere{} and web::port{8080}, or "
                "web::at{\"0.0.0.0:8080\"} alone");
  static_assert(((serve_option<Args> || detail::is_stop_token<Args> ||
                  !detail::made_on_each_core<Network, std::remove_reference_t<Args>>) &&
                 ...),
                "web::serve: net::run_on_every_core was not given this object (its type is among "
                "the template arguments above), and handlers change it: each core has another one, "
                "or all change a global one at the same time. Give it there, behind the program: a "
                "sync::guarded<...> for all cores, or net::one_each<...>() if each is to have its "
                "own. Or make it const");
  static_assert((!(serve_option<Args> && detail::names_server<std::remove_cvref_t<Args>>) && ...) ||
                    !detail::has_option<at, Args...>,
                "web::serve: web::found_as leads others to every address of this machine, and "
                "web::at serves one of them; give web::from_everywhere{} and web::port in its "
                "place, or leave the name out");
  static_assert((!(serve_option<Args> && detail::names_server<std::remove_cvref_t<Args>>) && ...) ||
                    detail::has_option<at, Args...> || // refused above
                    (std::same_as<std::remove_cvref_t<Args>, from_everywhere> || ...) ||
                    !detail::has_loopback<Network>(),
                "web::serve: web::found_as gives others a name for a server that refuses them; "
                "let them in with web::from_everywhere{}, or leave the name out");
  static_assert(!detail::password_in_the_open<Network, std::remove_cvref_t<Args>...>(),
                "web::password: over http others on the network can read the password on its way. "
                "Add web::https{}, or write web::password_over_http in its place if that is good "
                "enough here");
  auto state = std::tuple_cat(detail::as_state<Args>(args)...);
  return detail::serve_until_stopped<Api>(
      net, state, std::tuple_cat(detail::as_option<Args>(std::forward<Args>(args))...));
}

} // namespace vtr::web
