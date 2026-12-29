// Route tables as types (decision 0101). A route is a method, a path pattern, a handler
// and optional predicates (predicates.hpp); a table is a list of routes and groups:
//
//   std::string_view hello() { return "Hello\n"; }
//   web::result<todo> find(store& db, std::uint32_t id);
//   using api = web::routes<web::get<"/", hello>,
//                           web::get<"/todos/{id}", find>,
//                           web::get<"/ping", [] { return "pong"; }>,
//                           web::group<"/files", web::get<"/{path...}", serve_file>>>;
//
// A pattern is "/" or "/segment"...: a literal, a capture "{name}" whose kind comes from
// the handler's parameter (bind.hpp), or, last, a catch-all "{name...}" that takes the
// rest of the path after its '/', possibly empty. A group prefixes its routes' patterns
// ("" in a group is the prefix itself); groups nest. The router (router.hpp) dispatches
// a table by code generated from its patterns' texts (decision 0259).
//
// Precedence: at each segment a literal is tried first, then the captures (integers,
// booleans, text), then a catch-all; a request the first branch's routes do not take (a
// deeper path, another method, a predicate that refuses) falls through to the next. These
// are compile errors, each naming the routes: a malformed pattern; captures that do not
// match the handler's capture parameters; and two routes that can match one request
// unless one is the more specific at every segment where they differ (literal over
// capture over catch-all), they differ only by their web::accepts (a negotiated group),
// or a predicate on the same name with other values tells them apart. Decision 0101 has
// the rule and its three refusals.
#pragma once

#include <cstddef>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/detail/pattern.hpp>
#include <vtr/web/predicates.hpp>

namespace vtr::web {

// A route: `Method` (a token, compared with case as RFC 9110 9.1 says), `Path` (a pattern),
// `Handler` and its predicates and options (a json_limit: predicates.hpp).
template <fixed_string Method, fixed_string Path, auto Handler, route_option... Preds>
struct route {
  static_assert(detail::is_token(Method.view()), "web::route: a method is a token");
  static_assert((std::size_t{0} + ... + std::size_t{predicate<Preds>}) <= detail::max_predicates,
                "web::route: too many predicates");
  static constexpr std::string_view method = Method.view();
  static constexpr std::string_view path = Path.view();
  static constexpr auto path_text = Path;
  static constexpr auto handler = Handler;
  using predicates = detail::type_list<Preds...>;
};

template <fixed_string Path, auto Handler, route_option... Preds>
using get = route<"GET", Path, Handler, Preds...>;
template <fixed_string Path, auto Handler, route_option... Preds>
using post = route<"POST", Path, Handler, Preds...>;
template <fixed_string Path, auto Handler, route_option... Preds>
using put = route<"PUT", Path, Handler, Preds...>;
template <fixed_string Path, auto Handler, route_option... Preds>
using patch = route<"PATCH", Path, Handler, Preds...>;
template <fixed_string Path, auto Handler, route_option... Preds>
using delete_ = route<"DELETE", Path, Handler, Preds...>;
// HEAD needs no route of its own: a GET route answers it (the server sends no content).
template <fixed_string Path, auto Handler, route_option... Preds>
using head = route<"HEAD", Path, Handler, Preds...>;
template <fixed_string Path, auto Handler, route_option... Preds>
using options = route<"OPTIONS", Path, Handler, Preds...>;

// Routes and groups under a prefix ("/todos": no trailing '/'), or under none (""), after
// the filters that run before them (filters.hpp).
template <fixed_string Prefix, class... Items>
struct group {
  static_assert(Prefix.view().empty() ||
                    (Prefix.view().starts_with('/') && !Prefix.view().ends_with('/')),
                "web::group: a prefix starts with '/' and does not end with one");
  static constexpr std::string_view prefix = Prefix.view();
  static constexpr auto prefix_text = Prefix;
};

// A table: routes, groups and other tables.
template <class... Items>
struct routes {};

namespace detail {
template <class Table>
struct table;
}

// The number of routes in a table, its groups' included. Naming it checks the table.
template <class Table>
inline constexpr std::size_t route_count = detail::table<Table>::count;

} // namespace vtr::web

#include <vtr/web/detail/table.hpp>
