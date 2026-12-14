// Probe for research/web-minimal-api.md: a router whose dispatch code is generated at
// compile time from the declared routes, to be compared with the same routes dispatched by
// hand (route_trie_probe.cpp). Not vtr code: the shape a `web` routing core could take.
//
// A route is "METHOD /literal/{name:u32}/{name:str}" plus header predicates
// (header<"accept", "application/json", 406>). The router:
//   - parses every pattern at compile time (a malformed one does not compile);
//   - gives a literal segment precedence over a capture in the same position: a request
//     the literal's routes do not take (path below, method, headers) falls through to
//     the capture's;
//   - refuses, at compile time, two routes that can match the same request otherwise:
//     same method, same depth, every segment pair overlapping (equal literals, or two
//     captures) and no header predicate that tells them apart (the same header required
//     with different values);
//   - generates a trie over path segments as nested template instantiations: at each
//     depth, the distinct literals among the routes still possible (compared by length,
//     then bytes, against constants), then each capture type (parsed in place); at the
//     end of the path, the routes of that depth, tested on method, then headers;
//   - reads the request's header fields once, keeping the values of the names some
//     predicate tests (known at compile time), and only when some route has a predicate;
//   - converts captures to the handler's parameter types when the route is chosen
//     (u32 overflow: 400).
// No registration at run time, no type erasure, no allocation, no regex. Up to 256 routes
// and 8 segments (the mask and the segment array; both are constants here).
#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace gen {

// A string usable as a template argument.
template <std::size_t N>
struct fixed_string {
  char text[N]{};
  constexpr fixed_string(const char (&s)[N]) noexcept {
    for (std::size_t i = 0; i < N; ++i)
      text[i] = s[i];
  }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text, N - 1}; }
};

// The request as the router sees it: the parsed head's method, target and fields.
struct field {
  std::string_view name, value;
};
struct request {
  std::string_view method, target;
  std::span<const field> fields;
};

enum class kind : std::uint8_t { literal, u32, str };
inline constexpr std::size_t max_depth = 8, max_preds = 2, max_routes = 256;

struct segment {
  std::string_view text; // the literal, or the capture's name
  kind type = kind::literal;
};
// A header predicate: `name` (lower case) present with `value` (for content-type, the
// media type before any ';'). A request that matches a route's path and method but none
// of its predicates gets `fail` (406 for accept, 415 for content-type) unless another
// route matches.
struct predicate {
  std::string_view name, value;
  std::uint16_t fail = 404;
};
struct route_info {
  std::string_view method;
  segment segs[max_depth]{};
  std::size_t count = 0;
  predicate preds[max_preds]{};
  std::size_t npreds = 0;
};

template <fixed_string Name, fixed_string Value, std::uint16_t Fail = 404>
struct header {
  static constexpr predicate value{Name.view(), Value.view(), Fail};
};

// Called only in constant evaluation of a bad pattern: not constexpr, so the pattern
// fails to compile, with this name in the message.
void malformed_route_pattern();

constexpr route_info parse(std::string_view whole) {
  route_info out{};
  const std::size_t space = whole.find(' ');
  if (space == std::string_view::npos)
    malformed_route_pattern();
  out.method = whole.substr(0, space);
  std::string_view path = whole.substr(space + 1);
  if (path.empty() || path[0] != '/')
    malformed_route_pattern();
  if (path == "/")
    return out;
  while (!path.empty()) {
    path.remove_prefix(1);
    const std::size_t end = path.find('/');
    std::string_view s = path.substr(0, end);
    path = end == std::string_view::npos ? std::string_view{} : path.substr(end);
    if (s.empty() || out.count == max_depth)
      malformed_route_pattern();
    segment seg{s, kind::literal};
    if (s.front() == '{') {
      if (s.back() != '}')
        malformed_route_pattern();
      std::string_view in = s.substr(1, s.size() - 2);
      const std::size_t colon = in.find(':');
      seg.text = in.substr(0, colon);
      const std::string_view type = colon == std::string_view::npos ? "str" : in.substr(colon + 1);
      if (type == "u32")
        seg.type = kind::u32;
      else if (type == "str")
        seg.type = kind::str;
      else
        malformed_route_pattern();
    }
    out.segs[out.count++] = seg;
  }
  return out;
}

template <class F>
struct fn_traits;
template <class R, class... A>
struct fn_traits<R (*)(A...)> {
  using args = std::tuple<A...>;
  static constexpr std::size_t arity = sizeof...(A);
};

template <fixed_string P, auto Handler, class... Preds>
struct route {
  static_assert(sizeof...(Preds) <= max_preds);
  static constexpr auto handler = Handler;
  static constexpr route_info make() {
    route_info r = parse(P.view());
    ((r.preds[r.npreds++] = Preds::value), ...);
    return r;
  }
};

// u32 syntax for matching: 1 to 10 decimal digits. Conversion may still overflow (400).
constexpr bool is_u32(std::string_view s) noexcept {
  if (s.empty() || s.size() > 10)
    return false;
  for (char c : s)
    if (c < '0' || c > '9')
      return false;
  return true;
}

// Whether one segment can match the same text under both routes without either taking
// precedence. A literal takes precedence over a capture (the trie tries literals first),
// so that pair never overlaps; two literals overlap when equal, two captures always (u32
// and str both take any digits).
constexpr bool overlap(const segment& a, const segment& b) noexcept {
  if (a.type == kind::literal && b.type == kind::literal)
    return a.text == b.text;
  if (a.type == kind::literal || b.type == kind::literal)
    return false;
  return true;
}

constexpr bool exclusive(const route_info& a, const route_info& b) noexcept {
  for (std::size_t i = 0; i < a.npreds; ++i)
    for (std::size_t j = 0; j < b.npreds; ++j)
      if (a.preds[i].name == b.preds[j].name && a.preds[i].value != b.preds[j].value)
        return true;
  return false;
}

// Cheapest test first: the pairwise check is quadratic in the routes, and Clang's
// constant evaluator counts every step (its default limit is 2^20).
constexpr bool ambiguous(const route_info& a, const route_info& b) noexcept {
  if (a.count != b.count)
    return false;
  for (std::size_t i = 0; i < a.count; ++i)
    if (!overlap(a.segs[i], b.segs[i]))
      return false;
  return a.method == b.method && !exclusive(a, b);
}

// Instantiated with the indices of the first two routes that can match one request; the
// compiler's message names them.
template <std::size_t First, std::size_t Second>
struct ambiguous_routes {
  static_assert(First == Second, "two routes match the same request (indices in the type)");
  static constexpr bool ok = false;
};
template <std::size_t I>
struct ambiguous_routes<I, I> {
  static constexpr bool ok = true;
};

struct mask {
  std::uint64_t w[max_routes / 64]{};
  [[nodiscard]] constexpr bool has(std::size_t i) const noexcept {
    return (w[i / 64] >> (i % 64)) & 1u;
  }
  constexpr void set(std::size_t i) noexcept { w[i / 64] |= std::uint64_t{1} << (i % 64); }
};

template <std::size_t N>
struct views {
  std::string_view at[N == 0 ? 1 : N]{};
  std::size_t size = 0;
};
template <std::size_t N>
struct indices {
  std::size_t at[N == 0 ? 1 : N]{};
  std::size_t size = 0;
};

inline constexpr bool ieq(std::string_view a, std::string_view lower) noexcept {
  if (a.size() != lower.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    char c = a[i];
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c + 32);
    if (c != lower[i])
      return false;
  }
  return true;
}

inline constexpr std::string_view media_type(std::string_view v) noexcept {
  v = v.substr(0, v.find(';'));
  while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
    v.remove_suffix(1);
  return v;
}

template <class A>
bool convert(std::string_view text, A& out) noexcept {
  if constexpr (std::is_same_v<A, std::string_view>) {
    out = text;
    return true;
  } else {
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size();
  }
}

template <class... Routes>
class router {
public:
  static constexpr std::size_t count = sizeof...(Routes);
  static_assert(count <= max_routes);
  static constexpr route_info infos[count] = {Routes::make()...};

  // The distinct methods (bit i of `allow` is methods.at[i]) and predicate header names.
  static constexpr views<count> methods = [] {
    views<count> v;
    for (const route_info& r : infos) {
      bool seen = false;
      for (std::size_t i = 0; i < v.size; ++i)
        seen |= v.at[i] == r.method;
      if (!seen)
        v.at[v.size++] = r.method;
    }
    return v;
  }();
  static constexpr views<count * max_preds> header_names = [] {
    views<count * max_preds> v;
    for (const route_info& r : infos)
      for (std::size_t p = 0; p < r.npreds; ++p) {
        bool seen = false;
        for (std::size_t i = 0; i < v.size; ++i)
          seen |= v.at[i] == r.preds[p].name;
        if (!seen)
          v.at[v.size++] = r.preds[p].name;
      }
    return v;
  }();

  // The result of dispatch: the handler's status, or 404, 405 (with `allow`), 406, 415
  // or 400.
  struct outcome {
    int status;
    std::uint32_t allow = 0; // methods.at bits, for 405
  };

  static outcome dispatch(const request& r) noexcept {
    state s{r};
    if constexpr (header_names.size > 0) {
      for (const field& f : r.fields)
        [&]<std::size_t... K>(std::index_sequence<K...>) {
          (void)((ieq(f.name, header_names.at[K]) && s.headers[K].data() == nullptr
                      ? (s.headers[K] = f.value, true)
                      : false) ||
                 ...);
        }(std::make_index_sequence<header_names.size>{});
    }
    std::string_view path = r.target.substr(0, r.target.find('?'));
    if (path == "/")
      path = {};
    const int got = node<0, all()>(s, path);
    if (got >= 0)
      return {got};
    if (s.miss != 404)
      return {s.miss};
    if (s.allow)
      return {405, s.allow};
    return {404};
  }

private:
  static constexpr std::pair<std::size_t, std::size_t> first_ambiguity = [] {
    for (std::size_t i = 0; i < count; ++i)
      for (std::size_t j = i + 1; j < count; ++j)
        if (ambiguous(infos[i], infos[j]))
          return std::pair{i, j};
    return std::pair<std::size_t, std::size_t>{0, 0};
  }();
  static_assert(ambiguous_routes<first_ambiguity.first, first_ambiguity.second>::ok);

  struct state {
    const request& r;
    std::string_view segs[max_depth]{};
    std::string_view headers[header_names.size == 0 ? 1 : header_names.size]{};
    std::uint32_t allow = 0;
    int miss = 404;
  };

  static constexpr mask all() {
    mask m;
    for (std::size_t i = 0; i < count; ++i)
      m.set(i);
    return m;
  }
  static constexpr views<count> literals(std::size_t d, mask m) {
    views<count> v;
    for (std::size_t i = 0; i < count; ++i) {
      if (!m.has(i) || infos[i].count <= d || infos[i].segs[d].type != kind::literal)
        continue;
      bool seen = false;
      for (std::size_t k = 0; k < v.size; ++k)
        seen |= v.at[k] == infos[i].segs[d].text;
      if (!seen)
        v.at[v.size++] = infos[i].segs[d].text;
    }
    return v;
  }
  static constexpr mask with_literal(std::size_t d, mask m, std::string_view t) {
    mask out;
    for (std::size_t i = 0; i < count; ++i)
      if (m.has(i) && infos[i].count > d && infos[i].segs[d].type == kind::literal &&
          infos[i].segs[d].text == t)
        out.set(i);
    return out;
  }
  static constexpr mask with_capture(std::size_t d, mask m, kind k) {
    mask out;
    for (std::size_t i = 0; i < count; ++i)
      if (m.has(i) && infos[i].count > d && infos[i].segs[d].type == k)
        out.set(i);
    return out;
  }
  static constexpr bool any(mask m) {
    for (std::uint64_t w : m.w)
      if (w)
        return true;
    return false;
  }
  static constexpr bool deeper(std::size_t d, mask m) {
    for (std::size_t i = 0; i < count; ++i)
      if (m.has(i) && infos[i].count > d)
        return true;
    return false;
  }
  static constexpr indices<count> ending(std::size_t d, mask m) {
    indices<count> v;
    for (std::size_t i = 0; i < count; ++i)
      if (m.has(i) && infos[i].count == d)
        v.at[v.size++] = i;
    return v;
  }
  static constexpr std::size_t method_bit(std::string_view m) {
    for (std::size_t i = 0; i < methods.size; ++i)
      if (methods.at[i] == m)
        return i;
    return 0;
  }
  static constexpr std::size_t header_index(std::string_view n) {
    for (std::size_t i = 0; i < header_names.size; ++i)
      if (header_names.at[i] == n)
        return i;
    return 0;
  }

  // Depth D of the trie, with the routes in M still possible; `rest` is the unread path
  // ("" at its end, else starting with '/'). -1: no route below matches.
  template <std::size_t D, mask M>
  static int node(state& s, std::string_view rest) noexcept {
    if (rest.empty())
      return terminal<D, M>(s);
    if constexpr (D == max_depth || !deeper(D, M)) {
      return -1;
    } else {
      rest.remove_prefix(1);
      const std::size_t end = rest.find('/');
      const std::string_view seg = rest.substr(0, end);
      const std::string_view next =
          end == std::string_view::npos ? std::string_view{} : rest.substr(end);
      static constexpr views<count> lits = literals(D, M);
      int got = -1;
      [&]<std::size_t... I>(std::index_sequence<I...>) {
        (void)((seg == lits.at[I] ? (got = node<D + 1, with_literal(D, M, lits.at[I])>(s, next),
                                     true)
                                  : false) ||
               ...);
      }(std::make_index_sequence<lits.size>{});
      if (got >= 0)
        return got;
      if constexpr (any(with_capture(D, M, kind::u32))) {
        if (is_u32(seg)) {
          s.segs[D] = seg;
          got = node<D + 1, with_capture(D, M, kind::u32)>(s, next);
          if (got >= 0)
            return got;
        }
      }
      if constexpr (any(with_capture(D, M, kind::str))) {
        if (!seg.empty()) {
          s.segs[D] = seg;
          got = node<D + 1, with_capture(D, M, kind::str)>(s, next);
          if (got >= 0)
            return got;
        }
      }
      return -1;
    }
  }

  template <std::size_t D, mask M>
  static int terminal(state& s) noexcept {
    static constexpr indices<count> ids = ending(D, M);
    int result = -1;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)((try_route<ids.at[I]>(s, result)) || ...);
    }(std::make_index_sequence<ids.size>{});
    return result;
  }

  template <std::size_t I>
  static bool try_route(state& s, int& result) noexcept {
    static constexpr const route_info& info = infos[I];
    if (s.r.method != info.method) {
      s.allow |= std::uint32_t{1} << method_bit(info.method);
      return false;
    }
    bool ok = true;
    [&]<std::size_t... P>(std::index_sequence<P...>) {
      (void)((ok = [&] {
                const std::string_view have = s.headers[header_index(info.preds[P].name)];
                const std::string_view v =
                    info.preds[P].name == "content-type" ? media_type(have) : have;
                if (have.data() != nullptr && v == info.preds[P].value)
                  return true;
                s.miss = info.preds[P].fail;
                return false;
              }()) &&
             ...);
    }(std::make_index_sequence<info.npreds>{});
    if (!ok)
      return false;
    result = call<I>(s);
    return true;
  }

  template <std::size_t I>
  static int call(state& s) noexcept {
    using R = std::tuple_element_t<I, std::tuple<Routes...>>;
    using traits = fn_traits<std::remove_const_t<decltype(R::handler)>>;
    static constexpr auto depths = [] {
      indices<max_depth> v;
      for (std::size_t d = 0; d < infos[I].count; ++d)
        if (infos[I].segs[d].type != kind::literal)
          v.at[v.size++] = d;
      return v;
    }();
    static_assert(traits::arity == depths.size, "one handler parameter per capture, in order");
    return [&]<std::size_t... K>(std::index_sequence<K...>) -> int {
      static_assert(((infos[I].segs[depths.at[K]].type == kind::u32
                          ? std::is_same_v<std::tuple_element_t<K, typename traits::args>,
                                           std::uint32_t>
                          : std::is_same_v<std::tuple_element_t<K, typename traits::args>,
                                           std::string_view>) &&
                     ...),
                    "a {x:u32} capture binds std::uint32_t, a {x:str} one std::string_view");
      std::tuple<std::tuple_element_t<K, typename traits::args>...> args{};
      bool ok = true;
      ((ok = ok && convert(s.segs[depths.at[K]], std::get<K>(args))), ...);
      if (!ok)
        return 400;
      return R::handler(std::get<K>(args)...);
    }(std::make_index_sequence<traits::arity>{});
  }
};

} // namespace gen
