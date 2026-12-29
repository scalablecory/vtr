// A route table, computed once while compiling: its routes flattened out of their groups,
// each route's parsed description, the methods and the names the predicates read, how the
// paths are told apart (tree.hpp), and the check that no two routes can match one request
// (overlap.hpp; decision 0101). Every array here is a constant used as template arguments
// and in `if constexpr`: none of it is emitted into the program.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/detail/overlap.hpp>
#include <vtr/web/detail/pattern.hpp>
#include <vtr/web/detail/tree.hpp>
#include <vtr/web/filters.hpp>
#include <vtr/web/predicates.hpp>

namespace vtr::web {
template <fixed_string, fixed_string, auto, route_option...>
struct route;
template <fixed_string, class...>
struct group;
template <class...>
struct routes;
} // namespace vtr::web

namespace vtr::web::detail {

template <fixed_string A, fixed_string B>
consteval auto join() noexcept {
  fixed_string<A.length() + B.length() + 1> out{};
  for (std::size_t i = 0; i < A.length(); ++i)
    out.text[i] = A.text[i];
  for (std::size_t i = 0; i < B.length(); ++i)
    out.text[A.length() + i] = B.text[i];
  return out;
}

// A route with its full pattern (its groups' prefixes before its own path).
template <class Route, fixed_string Full>
struct placed;

template <class... Lists>
struct concat;
template <>
struct concat<> {
  using type = type_list<>;
};
template <class... A>
struct concat<type_list<A...>> {
  using type = type_list<A...>;
};
template <class... A, class... B, class... Rest>
struct concat<type_list<A...>, type_list<B...>, Rest...> {
  using type = typename concat<type_list<A..., B...>, Rest...>::type;
};

// The table a type derived from web::routes or web::group is (`struct api :
// web::routes<...> {};`, which keeps the names of the router's functions short).
template <class... Items>
routes<Items...> as_table(const routes<Items...>&);
template <fixed_string Prefix, class... Items>
group<Prefix, Items...> as_table(const group<Prefix, Items...>&);
template <class Item>
concept derived_table = requires(const Item& item) { as_table(item); };

// The routes of a table item under `Prefix`, as a type_list of placed routes. The primary
// template takes a type derived from a table.
template <fixed_string Prefix, class Item>
struct flatten {
  static_assert(derived_table<Item>, "web: a table holds web::route, web::group and "
                                     "web::routes, or types derived from them");
  using type = typename flatten<Prefix, decltype(as_table(std::declval<const Item&>()))>::type;
};
template <fixed_string Prefix, fixed_string M, fixed_string P, auto H, route_option... Preds>
struct flatten<Prefix, route<M, P, H, Preds...>> {
  using type = type_list<placed<route<M, P, H, Preds...>, join<Prefix, P>()>>;
};
template <fixed_string Prefix, fixed_string G, class... Items>
struct flatten<Prefix, group<G, Items...>> {
  using type = typename concat<typename flatten<join<Prefix, G>(), Items>::type...>::type;
};
template <fixed_string Prefix, class... Items>
struct flatten<Prefix, routes<Items...>> {
  using type = typename concat<typename flatten<Prefix, Items>::type...>::type;
};
// A group with filters: its routes are placed behind them (filters.hpp).
template <class... Items>
consteval bool filters_first() noexcept {
  bool seen_route = false, good = true;
  ((is_filter<Items>::value ? (void)(good &= !seen_route) : (void)(seen_route = true)), ...);
  return good;
}
template <class Guards, class List>
struct all_behind;
template <class... Guards, class... P>
struct all_behind<type_list<Guards...>, type_list<P...>> {
  using type = type_list<typename behind<P, Guards...>::type...>;
};
template <std::size_t Captures, class Item>
struct guards_of {
  using type = type_list<>;
};
template <std::size_t Captures, auto Fn>
struct guards_of<Captures, filter<Fn>> {
  using type = type_list<guard<Fn, Captures>>;
};
template <fixed_string Prefix, class Item>
struct flatten_route : flatten<Prefix, Item> {};
template <fixed_string Prefix, auto Fn>
struct flatten_route<Prefix, filter<Fn>> {
  using type = type_list<>;
};
constexpr std::size_t captures_in(std::string_view prefix) noexcept {
  std::size_t n = 0;
  for (const char c : prefix)
    n += c == '{' ? 1 : 0;
  return n;
}
template <fixed_string Prefix, fixed_string G, class... Items>
  requires(is_filter<Items>::value || ...)
struct flatten<Prefix, group<G, Items...>> {
  static_assert(filters_first<Items...>(),
                "web::filter: it stands before the routes of its group, since it runs before all "
                "of them");
  static constexpr auto prefix = join<Prefix, G>();
  using type = typename all_behind<
      typename concat<typename guards_of<captures_in(prefix.view()), Items>::type...>::type,
      typename concat<typename flatten_route<prefix, Items>::type...>::type>::type;
};
template <fixed_string Prefix, auto Fn>
struct flatten<Prefix, filter<Fn>> {
  static_assert(Prefix.length() == ~std::size_t{0},
                "web::filter: it stands in a web::group, before the routes that it is for");
  using type = type_list<>;
};

// A route's body limit (predicates.hpp's json_limit), or no_body_limit without one.
inline constexpr std::size_t no_body_limit = ~std::size_t{0};
template <class Option>
consteval std::size_t body_limit_of() noexcept {
  if constexpr (body_limit_option<Option>)
    return Option::body_limit;
  else
    return no_body_limit;
}

template <fixed_string M, fixed_string P, auto H, route_option... Preds, fixed_string Full>
struct placed<route<M, P, H, Preds...>, Full> {
  using route_type = route<M, P, H, Preds...>;
  static constexpr auto handler = H;
  using traits = handler_traits<std::remove_cvref_t<decltype(H)>>;
  using captures = capture_params<typename traits::args>;
  static constexpr std::string_view method = M.view();
  static constexpr std::string_view path = Full.view();
  static constexpr pattern parsed = parse_pattern(path);

  static_assert(parsed.error != pattern_error::no_leading_slash,
                "web: a route's pattern starts with '/'");
  static_assert(parsed.error != pattern_error::empty_segment,
                "web: a route's pattern has an empty segment (\"//\" or a trailing '/')");
  static_assert(parsed.error != pattern_error::bad_literal,
                "web: a literal segment holds a character outside RFC 3986 pchar, a '%', or "
                "is \".\" or \"..\"");
  static_assert(parsed.error != pattern_error::bad_capture,
                "web: a capture is \"{name}\" or \"{name...}\", the name [A-Za-z0-9_]");
  static_assert(parsed.error != pattern_error::rest_not_last,
                "web: a catch-all \"{name...}\" is the last segment");
  static_assert(parsed.error != pattern_error::too_deep, "web: a pattern has too many segments");
  static_assert(parsed.error != pattern_error::duplicate_name,
                "web: two captures of one pattern have one name");
  static_assert(captures::count == parsed.captures,
                "web: a pattern's captures and its handler's capture parameters differ in number");

  static constexpr route_info info = [] {
    route_info out{method, path, text_hash(method), parsed};
    std::size_t k = 0;
    for (std::uint8_t i = 0; i < out.pat.count; ++i) {
      segment& s = out.pat.segs[i];
      if (s.kind == seg_kind::literal)
        continue;
      if (s.kind == seg_kind::text)
        s.kind = captures::entries.at[k].kind;
      ++k;
    }
    (
        [&] {
          if constexpr (predicate<Preds>)
            out.preds[out.npreds++] = Preds::info;
        }(),
        ...);
    for (std::uint8_t i = 0; i < out.npreds; ++i)
      if (out.preds[i].kind == predicate_kind::accepts)
        out.accept = static_cast<std::int8_t>(i);
    return out;
  }();

  static_assert(!parsed.rest || captures::entries.at[captures::count - 1].text_view,
                "web: a catch-all binds a std::string_view");
  // The most bytes the route's body parameter reads (no_body_limit without a json_limit; at
  // most one per route, routes.hpp), only on a route whose handler binds the whole body.
  static constexpr std::size_t body_limit = [] {
    std::size_t out = no_body_limit;
    ((out = body_limit_of<Preds>() < out ? body_limit_of<Preds>() : out), ...);
    return out;
  }();
  static_assert((std::size_t{0} + ... + std::size_t{body_limit_option<Preds>}) <= 1,
                "web::route: at most one json_limit");
  static_assert(body_limit == no_body_limit || expects_whole_body<typename traits::args>::value,
                "web::json_limit: the route's handler binds no whole body");
  static constexpr bool distinct_predicates = [] {
    for (std::uint8_t i = 0; i < info.npreds; ++i)
      for (std::uint8_t j = i + 1; j < info.npreds; ++j)
        if (info.preds[i].kind == info.preds[j].kind && info.preds[i].name == info.preds[j].name)
          return false;
    return true;
  }();
  static_assert(distinct_predicates, "web: a route tests one field or parameter once");
};

// Distinct strings, in order of first appearance.
template <std::size_t N>
struct names {
  std::string_view at[N == 0 ? 1 : N]{};
  std::size_t size = 0;
  constexpr std::size_t add(std::string_view s) noexcept {
    for (std::size_t i = 0; i < size; ++i)
      if (at[i] == s)
        return i;
    at[size] = s;
    return size++;
  }
  [[nodiscard]] constexpr std::size_t find(std::string_view s) const noexcept {
    for (std::size_t i = 0; i < size; ++i)
      if (at[i] == s)
        return i;
    return size;
  }
};

template <class List>
struct table_of;
template <class... P>
struct table_of<type_list<P...>> {
  static constexpr std::size_t count = sizeof...(P);
  static_assert(count > 0, "web: a table has a route");
  static_assert(count <= max_routes, "web: too many routes in one table");

  template <std::size_t I>
  using at = __type_pack_element<I, P...>;

  static constexpr route_info infos[count] = {P::info...};
  // Whether a route's handler is a coroutine (returns a handler_task): only then does the
  // router return an awaited_response.
  static constexpr bool coroutines = (is_handler_task<typename P::traits::result>::value || ...);
  // Whether a route has a json_limit: only then does the router carry a body limit.
  static constexpr bool body_limits = ((P::body_limit != no_body_limit) || ...);
  // The segments of the deepest pattern, at least one.
  static constexpr std::size_t segments = [] {
    std::size_t most = 1;
    for (const route_info& r : infos)
      most = r.pat.count > most ? r.pat.count : most;
    return most;
  }();

  // The methods the routes name, then HEAD when a GET exists and no HEAD route does:
  // a method's id is its index here, its Allow bit 1 << id.
  static constexpr names<count + 1> methods = [] {
    names<count + 1> m{};
    bool get = false;
    for (const route_info& r : infos) {
      m.add(r.method);
      get |= r.method == "GET";
    }
    if (get)
      m.add("HEAD");
    return m;
  }();
  static_assert(methods.size <= 32, "web: at most 32 methods in one table");
  static constexpr std::size_t head_id = methods.find("HEAD");
  static constexpr std::size_t get_id = methods.find("GET");

  // The field names some predicate reads from the fields (host aside: the head has it),
  // and the query parameter names; a slot each in the matching state.
  static constexpr names<count * max_predicates> fields = [] {
    names<count * max_predicates> f{};
    for (const route_info& r : infos)
      for (std::uint8_t i = 0; i < r.npreds; ++i)
        if (r.preds[i].kind != predicate_kind::host && r.preds[i].kind != predicate_kind::query)
          f.add(r.preds[i].name);
    return f;
  }();
  static constexpr names<count * max_predicates> queries = [] {
    names<count * max_predicates> q{};
    for (const route_info& r : infos)
      for (std::uint8_t i = 0; i < r.npreds; ++i)
        if (r.preds[i].kind == predicate_kind::query)
          q.add(r.preds[i].name);
    return q;
  }();
  static constexpr bool reads_host = [] {
    for (const route_info& r : infos)
      for (std::uint8_t i = 0; i < r.npreds; ++i)
        if (r.preds[i].kind == predicate_kind::host)
          return true;
    return false;
  }();

  static constexpr auto tree =
      build_tree<(std::size_t{0} + ... + P::info.pat.captures), (P::path.size() + ...)>(infos);

  static constexpr overlaps<count> overlap = overlaps_of(infos, tree);
  static_assert(refuse<overlap.found.kind, at<overlap.found.first>, at<overlap.found.second>>::ok);

  // The filters of all routes, and whether there are any (filters.hpp).
  using guards = typename concat<typename filters_of<P>::type...>::type;
  static constexpr bool filtered = !std::same_as<guards, type_list<>>;
  static consteval bool chains_ok() noexcept {
    if constexpr (filtered)
      return (chain_check<P, guards, type_list<>, typename filters_of<P>::type>::ok && ...);
    else
      return true;
  }
  static_assert(chains_ok());
};

template <class Root>
struct table : table_of<typename flatten<fixed_string<1>{}, Root>::type> {};

} // namespace vtr::web::detail
