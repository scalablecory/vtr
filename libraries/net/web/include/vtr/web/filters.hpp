// Filters: functions that run before the routes of a group, and give them what they found:
//
//   struct customer { std::uint32_t id; };
//   web::handler_task<web::result<customer, web::unauthorized_t<"Bearer">>>
//   who_asks(shop& s, web::field<"authorization"> given, web::arena& arena);
//
//   using api = web::routes<
//       web::get<"/lamps", list>,
//       web::group<"/me", web::filter<who_asks>,
//                  web::get<"/bills", [](shop& s, const customer& c) { ... }>>>;
//
// A filter is a handler's kind of function: it binds what a handler does (bind.hpp) except
// the request, the response and the body, and may be a coroutine. When it returns a value,
// the next filter runs, then the route's handler, and each may take the value as `const T&`.
// When it returns another outcome of its web::result, that is the answer: nothing after it
// runs, and no byte of the request's body is read.
//
// The filters of a group stand before its routes. Those of an outer group run first. Each
// runs for every route of its group, whether or not the handler takes what it passes, and
// only once the request has a route: a path that no route has is 404, and one with another
// method 405, without a filter having run.
//
// Compile errors, each naming the types: a handler that takes what a filter passes while
// its route is not behind that filter; a passed type that a request could give as well (one
// that is read from a body, a path or a query); a filter after a route; an events route
// behind a filter, which would not run it.
//
// A filter with captures takes all those of its groups' prefix, in their order, or none.
// What it passes lives until the response is written. Text in it follows the rules of a
// handler's result: a view of state, of the request or of the arena.
#pragma once

#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// `Fn` runs before every route of the web::group that this stands in.
template <auto Fn>
struct filter {
  static constexpr auto function = Fn;
};

namespace detail {

template <class Item>
struct is_filter : std::false_type {};
template <auto Fn>
struct is_filter<filter<Fn>> : std::true_type {};

// What a filter's result passes on: the value of its web::result, or all of it.
template <class R>
struct passed_value {
  using type = R;
};
template <class T, class... E>
struct passed_value<result<T, E...>> {
  using type = T;
};
template <class T>
struct passed_value<handler_task<T>> : passed_value<T> {};

// `T` as filter `Fn` passes it. What a handler takes by this type is what the filter found:
// so nothing a client sends may ever become one.
template <class T, auto Fn>
struct passes {
  static_assert(!std::is_void_v<T> && !std::same_as<T, status> && !is_outcome<T>,
                "web::filter: it returns what it passes on: a web::result<T, ...>, or a T");
  static_assert(!body_parameter<T>::enabled,
                "web::filter: a request's body could give a handler the type that this filter "
                "passes (both are this type's template arguments): pass a type of its own, "
                "without json::fields");
  static_assert(!capture_type<T>,
                "web::filter: a path, a query or a field could give a handler the type that this "
                "filter passes (both are this type's template arguments): pass a struct of its "
                "own, without from_text");
  static_assert(std::is_class_v<T> && !std::is_const_v<T>,
                "web::filter: it passes a struct of its own");
  static_assert(!std::same_as<T, body_bytes> && !std::same_as<T, alloc::arena> &&
                    !std::same_as<T, cause> && !web_query<T> && !web_field<T>,
                "web::filter: it passes a struct of its own, not one that handlers bind already");
  using type = T;
};

// Filter `Fn` of a group whose prefix, with the outer groups', has `Captures` captures.
template <auto Fn, std::size_t Captures>
struct guard {
  static constexpr auto function = Fn;
  using traits = handler_traits<std::remove_cvref_t<decltype(Fn)>>;
  using value = typename passes<typename passed_value<typename traits::result>::type, Fn>::type;
  using captures = capture_params<typename traits::args>;
  static_assert(captures::count == 0 || captures::count == Captures,
                "web::filter: it takes all the captures of its groups' prefix, or none");
  static_assert(!reads_body<typename traits::args>::value,
                "web::filter: it runs before the body is read, and takes none of it");
};

// `Handler` streams its answer over a call that no filter comes before (events.hpp).
template <class Route, auto Fn>
struct unreached {
  static_assert(!is_event_route<std::remove_cvref_t<decltype(Route::handler)>>::value,
                "web::filter: an events route is behind this filter, which would not run for it "
                "(the route and the filter are this type's template arguments)");
  static constexpr bool ok = true;
};

// A route behind filters, the outermost first: `Placed` (table.hpp) with their guards.
template <class Placed, class... Guards>
struct placed_behind : Placed {
  using filters = type_list<Guards...>;
  static_assert((unreached<Placed, Guards::function>::ok && ...));
};
template <class Placed, class... Guards>
struct behind {
  using type = placed_behind<Placed, Guards...>;
};
template <class Placed, class... Inner, class... Guards>
struct behind<placed_behind<Placed, Inner...>, Guards...> {
  using type = placed_behind<Placed, Guards..., Inner...>;
};

// The guards of a table's route; none for one that is not behind a filter.
template <class Placed>
struct filters_of {
  using type = type_list<>;
};
template <class Placed, class... Guards>
struct filters_of<placed_behind<Placed, Guards...>> {
  using type = type_list<Guards...>;
};

template <class U, class Guards>
inline constexpr bool passed_among = false;
template <class U, class... Guards>
inline constexpr bool passed_among<U, type_list<Guards...>> =
    (std::same_as<U, typename Guards::value> || ...);

// A function's parameter of type `U`, which some filter of the table passes, though none does
// before the function runs.
template <class U, class Route>
struct not_behind {
  static_assert(sizeof(U) == 0,
                "web: a handler or filter takes what a web::filter passes, but its route is not "
                "behind that filter (the type and the route are this type's template arguments)");
  static constexpr bool ok = false;
};
template <class U, class Route>
struct passed_twice {
  static_assert(sizeof(U) == 0, "web::filter: two filters of one route pass the same type (the "
                                "type and the route are this type's template arguments)");
  static constexpr bool ok = false;
};

// Whether parameters `Args` ask for no value but those `Before` passes, of what `All` do.
template <class Args, class All, class Before, class Route>
struct takes_what_is_there;
template <class... A, class All, class Before, class Route>
struct takes_what_is_there<std::tuple<A...>, All, Before, Route> {
  template <class U>
  static consteval bool one() noexcept {
    if constexpr (passed_among<U, All> && !passed_among<U, Before>)
      return not_behind<U, Route>::ok;
    else
      return true;
  }
  static constexpr bool ok = (one<std::remove_cvref_t<A>>() && ...);
};

// The checks of one route's chain: `Before` are the guards already looked at.
template <class Route, class All, class Before, class Left>
struct chain_check;
template <class Route, class All, class... Before>
struct chain_check<Route, All, type_list<Before...>, type_list<>> {
  static constexpr bool ok =
      takes_what_is_there<typename Route::traits::args, All, type_list<Before...>, Route>::ok;
};
template <class Route, class All, class... Before, class Next, class... Left>
struct chain_check<Route, All, type_list<Before...>, type_list<Next, Left...>> {
  static consteval bool distinct() noexcept {
    if constexpr (passed_among<typename Next::value, type_list<Before...>>)
      return passed_twice<typename Next::value, Route>::ok;
    else
      return true;
  }
  static constexpr bool ok =
      distinct() &&
      takes_what_is_there<typename Next::traits::args, All, type_list<Before...>, Route>::ok &&
      chain_check<Route, All, type_list<Before..., Next>, type_list<Left...>>::ok;
};

} // namespace detail

} // namespace vtr::web
