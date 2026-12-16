// A route table, computed once while compiling: its routes flattened out of their groups,
// each route's parsed description, the methods and the names the predicates read, the
// trie over path segments, and the check that no two routes can match one request
// (routes.hpp; decision 0101). Every array here is a constant used as template arguments
// and in `if constexpr`: none of it is emitted into the program.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/detail/pattern.hpp>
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

// A route as the trie and the conflict check see it.
struct route_info {
  std::string_view method, path; // the method and the full pattern
  std::uint64_t method_hash = 0; // text_hash(method)
  pattern pat{};
  predicate_info preds[max_predicates]{};
  std::uint8_t npreds = 0;
  std::int8_t accept = -1; // the index of its accepts predicate, or -1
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
  // most one per route, routes.hpp), only on a route whose handler binds a body.
  static constexpr std::size_t body_limit = [] {
    std::size_t out = no_body_limit;
    ((out = body_limit_of<Preds>() < out ? body_limit_of<Preds>() : out), ...);
    return out;
  }();
  static_assert((std::size_t{0} + ... + std::size_t{body_limit_option<Preds>}) <= 1,
                "web::route: at most one json_limit");
  static_assert(body_limit == no_body_limit || reads_body<typename traits::args>::value,
                "web::json_limit: the route's handler binds no body");
  static constexpr bool distinct_predicates = [] {
    for (std::uint8_t i = 0; i < info.npreds; ++i)
      for (std::uint8_t j = i + 1; j < info.npreds; ++j)
        if (info.preds[i].kind == info.preds[j].kind && info.preds[i].name == info.preds[j].name)
          return false;
    return true;
  }();
  static_assert(distinct_predicates, "web: a route tests one field or parameter once");
};

// How two routes that share a method relate.
enum class conflict_kind : std::uint8_t {
  none,
  same_request,     // one shape, and nothing tells them apart (not an accepts group)
  captures_overlap, // two capture kinds in one position that both take some segment
  crossing,         // each is the more specific at some segment, so neither takes precedence
};

struct conflict {
  std::size_t first = 0, second = 0;
  conflict_kind kind = conflict_kind::none;
};

// The routes' types are the arguments of the type whose static_assert fails.
template <conflict_kind K, class First, class Second>
struct refuse {
  static constexpr bool ok = true;
};
template <class First, class Second>
struct refuse<conflict_kind::same_request, First, Second> {
  static_assert(sizeof(First) == 0,
                "web: two routes match the same requests, with nothing to tell them apart (the "
                "routes are this type's template arguments)");
  static constexpr bool ok = false;
};
template <class First, class Second>
struct refuse<conflict_kind::captures_overlap, First, Second> {
  static_assert(sizeof(First) == 0,
                "web: two routes have captures of different kinds in one position that take the "
                "same segment (the routes are this type's template arguments)");
  static constexpr bool ok = false;
};
template <class First, class Second>
struct refuse<conflict_kind::crossing, First, Second> {
  static_assert(sizeof(First) == 0,
                "web: two routes match one request and each is the more specific at some segment "
                "(a capture takes the other's literal): neither takes precedence (the routes are "
                "this type's template arguments)");
  static constexpr bool ok = false;
};

// Whether some predicate of `a` and one of `b` test one name of one kind for different
// values, so that no request passes both (accepts aside: one request accepts many types).
constexpr bool exclusive(const route_info& a, const route_info& b) noexcept {
  for (std::uint8_t i = 0; i < a.npreds; ++i)
    for (std::uint8_t j = 0; j < b.npreds; ++j) {
      const predicate_info& p = a.preds[i];
      const predicate_info& q = b.preds[j];
      if (p.kind != predicate_kind::accepts && p.kind == q.kind && p.name == q.name &&
          p.value != q.value)
        return true;
    }
  return false;
}

// How one position of two patterns compares.
enum class seg_order : std::uint8_t { equal, first, second, incomparable, disjoint };

constexpr seg_order compare_segments(const segment& a, const segment& b) noexcept {
  const bool la = a.kind == seg_kind::literal, lb = b.kind == seg_kind::literal;
  if (la && lb)
    return same_text(a.hash, a.text, b.hash, b.text) ? seg_order::equal : seg_order::disjoint;
  if (la)
    return syntax_ok(b.kind, a.text) ? seg_order::first : seg_order::disjoint;
  if (lb)
    return syntax_ok(a.kind, b.text) ? seg_order::second : seg_order::disjoint;
  if (a.kind == b.kind)
    return seg_order::equal;
  return kinds_overlap(a.kind, b.kind) ? seg_order::incomparable : seg_order::disjoint;
}

// The conflict between two routes, if any (decision 0101). Cheapest test first: the check
// is quadratic in the routes and the constant evaluator counts its steps.
constexpr conflict_kind conflict_of(const route_info& a, const route_info& b) noexcept {
  if (!same_text(a.method_hash, a.method, b.method_hash, b.method) || exclusive(a, b))
    return conflict_kind::none;
  bool first = false, second = false, incomparable = false;
  const std::uint8_t na = a.pat.count, nb = b.pat.count;
  std::uint8_t p = 0;
  bool covered = false; // a catch-all took the rest of both
  for (; p < na && p < nb; ++p) {
    const segment& sa = a.pat.segs[p];
    const segment& sb = b.pat.segs[p];
    if (sa.kind == seg_kind::rest || sb.kind == seg_kind::rest) {
      if (sa.kind != seg_kind::rest)
        first = true;
      else if (sb.kind != seg_kind::rest)
        second = true;
      covered = true;
      break;
    }
    switch (compare_segments(sa, sb)) {
    case seg_order::disjoint:
      return conflict_kind::none;
    case seg_order::first:
      first = true;
      break;
    case seg_order::second:
      second = true;
      break;
    case seg_order::incomparable:
      incomparable = true;
      break;
    case seg_order::equal:
      break;
    }
  }
  if (!covered && na != nb)
    return conflict_kind::none;
  if (incomparable)
    return conflict_kind::captures_overlap;
  if (first && second)
    return conflict_kind::crossing;
  if (first || second)
    return conflict_kind::none;
  if (a.accept >= 0 && b.accept >= 0 && a.preds[a.accept].value != b.preds[b.accept].value)
    return conflict_kind::none; // a negotiated group
  return conflict_kind::same_request;
}

// One trie node: its literal edges, its capture children by kind, and the routes that end
// here or take the rest of the path from here (declaration order), as ranges of the
// trie's arrays.
struct trie_node {
  std::uint8_t depth = 0;
  std::uint16_t first_edge = 0, edge_count = 0;
  std::uint16_t child[capture_kinds] = {no_node, no_node, no_node, no_node};
  std::uint16_t first_end = 0, end_count = 0;
  std::uint16_t first_rest = 0, rest_count = 0;
};
struct trie_edge {
  std::string_view text;
  std::uint16_t child = no_node;
};

// The trie of a table of `Routes` routes with `Segments` segments in all.
template <std::size_t Routes, std::size_t Segments>
struct trie {
  trie_node nodes[Segments + 1]{};
  trie_edge edges[Segments == 0 ? 1 : Segments]{};
  std::uint16_t ids[Routes]{}; // route indices, by node: its ending routes, then its rest
  std::uint16_t node_count = 1;
  std::uint8_t max_depth = 0; // the deepest node
};

constexpr std::size_t capture_index(seg_kind k) noexcept {
  return static_cast<std::size_t>(k) - static_cast<std::size_t>(seg_kind::digits);
}

// Builds the trie: one walk per route from the root, a node per distinct literal or
// capture kind at each position, then every list laid out contiguously by node.
template <std::size_t Routes, std::size_t Segments>
constexpr trie<Routes, Segments> build_trie(const route_info (&infos)[Routes]) noexcept {
  struct build_node {
    std::uint16_t first_edge = no_node, last_edge = no_node;
    std::uint16_t end_head = no_node, end_tail = no_node;
    std::uint16_t rest_head = no_node, rest_tail = no_node;
  };
  struct build_edge {
    std::string_view text;
    std::uint64_t hash = 0;
    std::uint16_t child = no_node, next = no_node;
  };
  trie<Routes, Segments> out{};
  build_node bn[Segments + 1]{};
  build_edge be[Segments == 0 ? 1 : Segments]{};
  std::uint16_t next_route[Routes]{};
  std::uint16_t edges = 0;
  for (std::uint16_t r = 0; r < Routes; ++r) {
    const pattern& pat = infos[r].pat;
    std::uint16_t at = 0; // the node the walk is at
    bool rest = false;
    for (std::uint8_t d = 0; d < pat.count; ++d) {
      const segment& s = pat.segs[d];
      if (s.kind == seg_kind::rest) {
        rest = true;
        break;
      }
      std::uint16_t child = no_node;
      if (s.kind == seg_kind::literal) {
        for (std::uint16_t e = bn[at].first_edge; e != no_node; e = be[e].next)
          if (same_text(be[e].hash, be[e].text, s.hash, s.text)) {
            child = be[e].child;
            break;
          }
        if (child == no_node) {
          child = out.node_count++;
          be[edges] = {s.text, s.hash, child, no_node};
          if (bn[at].last_edge == no_node)
            bn[at].first_edge = edges;
          else
            be[bn[at].last_edge].next = edges;
          bn[at].last_edge = edges++;
        }
      } else {
        std::uint16_t& slot = out.nodes[at].child[capture_index(s.kind)];
        if (slot == no_node)
          slot = out.node_count++;
        child = slot;
      }
      out.nodes[child].depth = static_cast<std::uint8_t>(d + 1);
      if (d + 1 > out.max_depth)
        out.max_depth = static_cast<std::uint8_t>(d + 1);
      at = child;
    }
    std::uint16_t& head = rest ? bn[at].rest_head : bn[at].end_head;
    std::uint16_t& tail = rest ? bn[at].rest_tail : bn[at].end_tail;
    next_route[r] = no_node;
    if (tail == no_node)
      head = r;
    else
      next_route[tail] = r;
    tail = r;
  }
  std::uint16_t e_out = 0, id_out = 0;
  for (std::uint16_t n = 0; n < out.node_count; ++n) {
    trie_node& node = out.nodes[n];
    node.first_edge = e_out;
    for (std::uint16_t e = bn[n].first_edge; e != no_node; e = be[e].next)
      out.edges[e_out++] = {be[e].text, be[e].child};
    node.edge_count = static_cast<std::uint16_t>(e_out - node.first_edge);
    node.first_end = id_out;
    for (std::uint16_t r = bn[n].end_head; r != no_node; r = next_route[r])
      out.ids[id_out++] = r;
    node.end_count = static_cast<std::uint16_t>(id_out - node.first_end);
    node.first_rest = id_out;
    for (std::uint16_t r = bn[n].rest_head; r != no_node; r = next_route[r])
      out.ids[id_out++] = r;
    node.rest_count = static_cast<std::uint16_t>(id_out - node.first_rest);
  }
  return out;
}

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
  static constexpr std::size_t segments = (std::size_t{0} + ... + P::info.pat.count);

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

  static constexpr trie<count, segments> tree = build_trie<count, segments>(infos);

  static constexpr conflict found = [] {
    for (std::size_t i = 0; i < count; ++i)
      for (std::size_t j = i + 1; j < count; ++j)
        if (const conflict_kind k = conflict_of(infos[i], infos[j]); k != conflict_kind::none)
          return conflict{i, j, k};
    return conflict{};
  }();
  static_assert(refuse<found.kind, at<found.first>, at<found.second>>::ok);
};

template <class Root>
struct table : table_of<typename flatten<fixed_string<1>{}, Root>::type> {};

} // namespace vtr::web::detail
