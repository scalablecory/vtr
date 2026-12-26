// Which routes of a table one request can reach (decision 0101): the conflicts, each a
// compile error that names both routes, and the paths that more than one pattern takes,
// which the matcher (match.hpp) and the Allow values (allow.hpp) need. All of it runs while
// compiling.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/web/detail/pattern.hpp>
#include <vtr/web/detail/tree.hpp>

namespace vtr::web::detail {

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

// The conflict between two routes, if any (decision 0101).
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

// What the check of a table finds: its first conflict, by the two routes' indices, and which
// leaves share a path with another. A leaf is the routes of one pattern, a range of the
// tree's ids, and is known by where the range starts.
template <std::size_t Routes>
struct overlaps {
  conflict found{};
  bool shared[Routes]{};
  std::uint16_t first[Routes]{}, routes[Routes]{}; // the leaves, by their patterns' order
  std::uint16_t leaves = 0;
};

// Goes through the pairs of routes that one path can reach. The patterns are ordered as
// strings, so those that begin with the same segments stand together, and each pattern with
// a capture goes down the list once: a segment that no path shares with its own passes over
// all the patterns that have it. (All pairs of 200 routes are over a million steps of
// Clang's constant evaluator, its limit for one constant.)
template <std::size_t Routes, std::size_t Captures, std::size_t Chars>
struct overlap_check {
  using u16 = std::uint16_t;
  const route_info (&infos)[Routes];
  const path_tree<Routes, Captures, Chars>& tree;
  overlaps<Routes> out{};
  std::uint8_t same[Routes]{}; // by leaf: the segments it shares with the leaf before it

  // The first route of a leaf: they have one pattern.
  constexpr u16 route(u16 leaf) const { return tree.ids[out.first[leaf]]; }
  constexpr const pattern& pattern_of(u16 leaf) const { return infos[route(leaf)].pat; }

  constexpr bool before(u16 a, u16 b) const { // by where the leaves start in tree.ids
    const u16 x = tree.ids[a], y = tree.ids[b];
    for (std::size_t i = 0;; ++i) {
      if (i == tree.len[x] || i == tree.len[y])
        return tree.len[x] < tree.len[y];
      const unsigned char c = tree.code_at(x, i), d = tree.code_at(y, i);
      if (c != d)
        return c < d;
    }
  }

  // The leaves, merged into order.
  constexpr void sort_leaves() {
    u16 from[Routes]{}, count_at[Routes]{}, merged[Routes]{};
    std::size_t n = 0;
    const auto add = [&](u16 first, u16 count) {
      if (count == 0)
        return;
      from[n++] = first;
      count_at[first] = count;
    };
    for (u16 i = 0; i < tree.node_count; ++i) {
      add(tree.nodes[i].first_end, tree.nodes[i].ends);
      add(tree.nodes[i].first_rest, tree.nodes[i].rests);
    }
    for (std::size_t width = 1; width < n; width *= 2) {
      for (std::size_t lo = 0; lo < n; lo += 2 * width) {
        const std::size_t mid = lo + width < n ? lo + width : n;
        const std::size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
        std::size_t a = lo, b = mid;
        for (std::size_t k = lo; k < hi; ++k)
          merged[k] = a < mid && (b == hi || !before(from[b], from[a])) ? from[a++] : from[b++];
      }
      for (std::size_t k = 0; k < n; ++k)
        from[k] = merged[k];
    }
    for (std::size_t k = 0; k < n; ++k) {
      out.first[k] = from[k];
      out.routes[k] = count_at[from[k]];
    }
    out.leaves = static_cast<u16>(n);
  }

  static constexpr std::uint8_t same_segments(const pattern& a, const pattern& b) {
    std::uint8_t d = 0;
    while (d < a.count && d < b.count && a.segs[d].kind == b.segs[d].kind &&
           (a.segs[d].kind != seg_kind::literal ||
            same_text(a.segs[d].hash, a.segs[d].text, b.segs[d].hash, b.segs[d].text)))
      ++d;
    return d;
  }

  // Keeps the pair with the lowest indices of those in conflict.
  constexpr void check_pair(u16 a, u16 b) {
    const u16 i = a < b ? a : b, j = a < b ? b : a;
    if (out.found.kind != conflict_kind::none &&
        (out.found.first < i || (out.found.first == i && out.found.second <= j)))
      return;
    if (const conflict_kind kind = conflict_of(infos[i], infos[j]); kind != conflict_kind::none)
      out.found = {i, j, kind};
  }
  constexpr void check_leaves(u16 a, u16 b) {
    for (u16 x = 0; x < out.routes[a]; ++x)
      for (u16 y = a == b ? static_cast<u16>(x + 1) : u16{0}; y < out.routes[b]; ++y)
        check_pair(tree.ids[out.first[a] + x], tree.ids[out.first[b] + y]);
  }

  // Leaf `a`, whose pattern has a capture, against every other.
  constexpr void go_down(u16 a) {
    const pattern& mine = pattern_of(a);
    // Of the leaf looked at last: the segments compared, up to the one that decided, and
    // whether a path can be both its and mine. A leaf that has all of those has its answer.
    std::uint8_t d = 0;
    bool meets = false;
    for (u16 b = 0; b < out.leaves; ++b) {
      if (b == 0 || same[b] <= d) {
        d = same[b];
        const pattern& its = pattern_of(b);
        for (;; ++d) {
          const bool rest = (d < mine.count && mine.segs[d].kind == seg_kind::rest) ||
                            (d < its.count && its.segs[d].kind == seg_kind::rest);
          meets = rest || (d == mine.count && d == its.count);
          if (rest || d == mine.count || d == its.count ||
              compare_segments(mine.segs[d], its.segs[d]) == seg_order::disjoint)
            break;
        }
      }
      if (a == b || !meets)
        continue;
      out.shared[out.first[a]] = out.shared[out.first[b]] = true;
      check_leaves(a, b);
    }
  }

  constexpr void run() {
    sort_leaves();
    for (u16 b = 1; b < out.leaves; ++b)
      same[b] = same_segments(pattern_of(b), pattern_of(static_cast<u16>(b - 1)));
    for (u16 a = 0; a < out.leaves; ++a) {
      check_leaves(a, a);
      if (pattern_of(a).captures != 0) // two patterns without never share a path
        go_down(a);
    }
  }
};

template <std::size_t Routes, std::size_t Captures, std::size_t Chars>
constexpr overlaps<Routes> overlaps_of(const route_info (&infos)[Routes],
                                       const path_tree<Routes, Captures, Chars>& tree) {
  overlap_check<Routes, Captures, Chars> check{infos, tree};
  check.run();
  return check.out;
}

} // namespace vtr::web::detail
