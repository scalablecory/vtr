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
// the request, the response and the body, and may be a coroutine. It returns a web::result
// (or a web::handler_task of one). When that holds a value, the next filter runs, then the
// route's handler, and each may take the value as `const T&` or as a copy. When it holds
// another outcome, that is the answer: nothing after it runs, and the router reads no byte of
// the request's body.
//
// That answer is a refusal: a status of 4xx or 5xx. Any other that a filter returns, as the
// 200 of another server that it hands on, throws vtr::invalid_argument, whose text names the
// filter, and the request is answered with 500; a declared one does not compile.
//
// The value is a struct of the program's own that is somebody: a type that can also mean
// nobody (a std::optional, a pointer, a bool) would let the handler run for nobody, so it
// does not compile. A filter that knows nobody says so with an outcome.
//
// The filters of a group stand before its routes. Those of an outer group run first. Each
// runs for every route of its group, whether or not the handler takes what it passes, and
// only once the request has a route: a path that no route has is 404, and one with another
// method 405, without a filter having run.
//
// Compile errors, each naming the types: a handler, an events function or a member function
// of a passed type while its route is not behind that filter; one that could change what was
// passed (`T&`); a passed type that a request could give as well (one that is read from a
// body, a path or a query), or a handler that reads a base of it from the body; a filter
// after a route; an events route behind a filter, which would not run it.
//
// A filter with captures takes all those of its groups' prefix, in their order, or none.
// What it passes lives until the response is written. Text in it follows the rules of a
// handler's result: a view of state, of the request or of the arena. A filter's web::arena&
// is one of its own, which lives as long as what it passes, also when a handler takes the
// request's arena and gives it back. A coroutine's frame lies in the arena that it takes: only
// a filter that is none may release() it.
#pragma once

#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

struct problem; // vtr-web-json's <vtr/web/json.hpp>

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

// What a filter's result passes on: the value of its web::result. A filter that returns
// anything else could not refuse.
struct cannot_refuse {};
template <class R>
struct passed_value {
  using type = cannot_refuse;
};
template <class T, class... E>
struct passed_value<result<T, E...>> {
  using type = T;
};
template <class T>
struct passed_value<handler_task<T>> : passed_value<T> {};

// A type with a state that means nobody, or that is not a finished value: something to test
// or to look through (a std::optional, a pointer of any kind, a std::expected, an error
// code), a container, a variant, a tuple, or a coroutine's task.
template <class T>
concept may_be_nobody = std::is_constructible_v<bool, const T&> || requires(const T& t) { *t; } ||
                        requires(const T& t) { t.has_value(); } || requires(const T& t) {
                          t.begin();
                          t.end();
                        } || requires(const T& t) { t.valueless_by_exception(); } || requires {
                          std::tuple_size<T>::value;
                        } || requires { typename T::promise_type; };

// What a handler returns to answer with, and no finding.
template <class T>
inline constexpr bool is_answer =
    std::same_as<T, status> || std::same_as<T, problem> || is_outcome<T>;
template <class T, class... E>
inline constexpr bool is_answer<result<T, E...>> = true;
template <class T>
inline constexpr bool is_answer<created_with<T>> = true;

// `T` as filter `Fn` passes it. What a handler takes by this type is what the filter found:
// so nothing a client sends may ever become one, and each value is somebody.
template <class T, auto Fn>
struct passes {
  static_assert(!std::same_as<T, cannot_refuse>,
                "web::filter: it returns a web::result with what it passes and its refusals, as "
                "web::result<customer, web::unauthorized_t<\"Bearer\">>, or a web::handler_task "
                "of one");
  static_assert((!may_be_nobody<T> && !is_answer<T>) || // or a number or a text: below
                    (capture_type<T> && !std::same_as<T, bool>),
                "web::filter: what it passes can also mean nobody, and the handler would run for "
                "nobody (the type is this type's template argument): pass a struct of its own, as "
                "web::result<customer, web::unauthorized_t<\"Bearer\">>, and return "
                "web::unauthorized<\"Bearer\">() for nobody");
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

// Whether each outcome that a filter's result declares refuses the request. A result that
// declares none may hold any status, which is looked at when it is returned (behind.hpp).
template <class R>
inline constexpr bool only_refusals = true;
template <class T, class... E>
inline constexpr bool only_refusals<result<T, E...>> = ([] {
  if constexpr (is_status_of<E>::value)
    return E::code >= 400;
  else
    return true; // 401 and 503
}() && ...);
template <class T>
inline constexpr bool only_refusals<handler_task<T>> = only_refusals<T>;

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
  static_assert(only_refusals<typename traits::result>,
                "web::filter: it declares an outcome under 400, which refuses nobody: a filter "
                "passes what it found, or answers with a 4xx or 5xx");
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

template <class U, class Route>
struct could_change {
  static_assert(sizeof(U) == 0,
                "web: a handler or filter takes what a web::filter passed in a form that could "
                "change it for those after it (the type and the route are this type's template "
                "arguments): take it as const T&, or as a copy");
  static constexpr bool ok = false;
};
template <class U, class Route>
struct part_from_body {
  static_assert(sizeof(U) == 0,
                "web: a handler reads from the body what is also a base of what a web::filter of "
                "its group passes (the base and the route are this type's template arguments): "
                "give the body a type of its own");
  static constexpr bool ok = false;
};

template <class U, class Guards>
inline constexpr bool base_among = false;
template <class U, class... Guards>
inline constexpr bool base_among<U, type_list<Guards...>> =
    (std::is_base_of_v<U, typename Guards::value> || ...);

// Whether parameters `Args` ask for no value but those `Before` passes, of what `All` do,
// and cannot change one.
template <class Args, class All, class Before, class Route>
struct takes_what_is_there;
template <class... A, class All, class Before, class Route>
struct takes_what_is_there<std::tuple<A...>, All, Before, Route> {
  template <class P>
  static consteval bool one() noexcept {
    using U = std::remove_cvref_t<P>;
    if constexpr (passed_among<U, All> && !passed_among<U, Before>)
      return not_behind<U, Route>::ok;
    else if constexpr (passed_among<U, Before> && !std::same_as<P, U> && !std::same_as<P, const U&>)
      return could_change<U, Route>::ok;
    else if constexpr (body_parameter<U>::enabled && base_among<U, Before>)
      return part_from_body<U, Route>::ok;
    else
      return true;
  }
  static constexpr bool ok = (one<A>() && ...);
};

// The parameters of a function that a route calls, with the object that a member function is
// called on as the first of them.
template <class Object, class Args>
struct with_object;
template <class Object, class... A>
struct with_object<Object, std::tuple<A...>> {
  using type = std::tuple<Object&, A...>;
};
template <class... A>
struct with_object<void, std::tuple<A...>> {
  using type = std::tuple<A...>;
};
template <class Traits>
using called_with = typename with_object<typename Traits::object, typename Traits::args>::type;

// What the route's own function is: its handler, or what an events route streams with.
template <class Route>
struct function_of {
  using traits = typename Route::traits;
};
template <class Route>
  requires is_event_route<std::remove_cvref_t<decltype(Route::handler)>>::value
struct function_of<Route> : is_event_route<std::remove_cvref_t<decltype(Route::handler)>> {};

// The checks of one route's chain: `Before` are the guards already looked at.
template <class Route, class All, class Before, class Left>
struct chain_check;
template <class Route, class All, class... Before>
struct chain_check<Route, All, type_list<Before...>, type_list<>> {
  static constexpr bool ok = takes_what_is_there<called_with<typename function_of<Route>::traits>,
                                                 All, type_list<Before...>, Route>::ok;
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
      takes_what_is_there<called_with<typename Next::traits>, All, type_list<Before...>,
                          Route>::ok &&
      chain_check<Route, All, type_list<Before..., Next>, type_list<Left...>>::ok;
};

} // namespace detail

} // namespace vtr::web
