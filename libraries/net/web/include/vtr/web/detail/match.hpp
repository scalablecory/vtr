// Matching a request's path against a table: code generated from the table's tree
// (tree.hpp), one function per node, instantiated on the node's index (decision 0259).
//
// A text of the table is compared once, whole, after its length or a byte has told it from
// the others. Where texts, captures and a catch-all may follow one place they are tried in
// that order, the captures by kind; a capture's syntax is checked on the raw segment, which
// is kept for binding. A path whose routes take nothing (another method, a predicate that
// refuses) falls through to the next way on.
//
// Every step is a tail call, and a node that does not match goes on to the next way that is
// left, which the compiler knows: no node waits for another's answer, but for the routes of
// a path that another pattern takes too.
//
// The walk takes the path as it stands. Only an escape of an unreserved character stands for
// its character (RFC 3986 2.2, 6.2.2.2), so a path with a '%' that no route took is walked
// again, over a copy with those decoded (from_start). So is one of which a capture is to take
// a '%', unless that capture was the first way tried: an earlier way, a text or a capture
// with a text behind it, may match the decoded path and comes first. (A route that takes a
// path with a '%' as it stands has the '%' in a capture: its texts hold none.) The copy is
// bounded by the table's texts. Captures are of the request as it was sent: a route found
// over the copy takes them from there, and checks their syntax there.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/web/detail/choose.hpp>
#include <vtr/web/detail/table.hpp>
#include <vtr/web/detail/tree.hpp>
#include <vtr/web/detail/words.hpp>

namespace vtr::web::detail {

// The matcher of table `T`. In every function `p` is where the walk is and `n` the
// characters left.
template <class T>
struct matcher : chooser<T> {
  using state = match_state<T>;
  using chooser<T>::tree;

  // Matches `path`, which starts with a '/': true when a route took the request. The state's
  // head and method are set, and what the predicates read.
  template <class Sink>
  [[gnu::always_inline]] static bool match(state& s, Sink& sink, std::string_view path) {
    s.path = path.data();
    s.end = path.data() + path.size();
    return go<0>(s, sink, path.data(), path.size());
  }

private:
  using u16 = std::uint16_t;
  static constexpr auto steps = steps_of(tree);
  // The tree's characters as an object of their own, for equals_text: a reference to an
  // array inside `tree` costs GCC 2 s of a table of 200 routes.
  static constexpr auto texts = std::to_array(tree.code);

  // Goes on from node N, which did not match at p.
  template <u16 N, class Sink>
  [[gnu::always_inline]] static bool miss(state& s, Sink& sink, const char* p, std::size_t n) {
    static constexpr next_try next = steps.miss[N];
    if constexpr (next.node == no_node)
      return nothing_left(s, sink);
    else if constexpr (next.at == way::none)
      return with_captures<tree.nodes[next.node].other>(s, sink, p, n); // no node took a byte
    else
      return again<next.node, next.at>(s, sink);
  }
  // Where many misses go on: a function each, not a copy in every one of them.
  template <u16 N, class Sink>
  [[gnu::noinline]] static bool with_captures(state& s, Sink& sink, const char* p, std::size_t n) {
    return go<N>(s, sink, p, n);
  }
  template <u16 N, way W, class Sink>
  [[gnu::noinline]] static bool again(state& s, Sink& sink) {
    const char* const p = s.at[tree.nodes[N].segment];
    return take_way<N, W>(s, sink, p, static_cast<std::size_t>(s.end - p));
  }

  // The answer of the routes ids[First, First + Count): what negotiates is large, and one
  // function for the path and its copy.
  template <u16 First, u16 Count, class Sink>
  [[gnu::always_inline]] static bool answer(state& s, Sink& sink) {
    if constexpr (chooser<T>::template negotiates<First, Count>)
      return negotiated<First, Count>(s, sink);
    else
      return chooser<T>::template choose<First, Count>(s, sink);
  }
  template <u16 First, u16 Count, class Sink>
  [[gnu::noinline]] static bool negotiated(state& s, Sink& sink) {
    return chooser<T>::template choose<First, Count>(s, sink);
  }
  template <u16 First, u16 Count, class Sink>
  [[gnu::noinline]] static bool captured(state& s, Sink& sink) {
    return answer<First, Count>(s, sink);
  }

  // The whole path is the pattern of the routes ids[First, First + Count), at node N.
  template <u16 First>
  static constexpr const pattern& pattern_of = T::infos[tree.ids[First]].pat;
  template <u16 N, u16 First, u16 Count, class Sink>
  [[gnu::always_inline]] static bool leaf(state& s, Sink& sink, const char* p, std::size_t n) {
    if constexpr (steps.miss[N].node != no_node && T::overlap.shared[First])
      return shared_leaf<N, First, Count>(s, sink, p, n);
    else if constexpr (pattern_of<First>.captures == 0)
      return answer<First, Count>(s, sink);
    else if (s.copied) [[unlikely]]
      return recaptured(s, sink, kinds<First>.data(), pattern_of<First>.count,
                        &captured<First, Count, Sink>);
    else
      return captured<First, Count>(s, sink);
  }
  // A leaf that waits for the answer: when its routes refuse, another pattern may take the
  // path.
  template <u16 N, u16 First, u16 Count, class Sink>
  [[gnu::noinline]] static bool shared_leaf(state& s, Sink& sink, const char* p, std::size_t n) {
    if constexpr (pattern_of<First>.captures != 0) {
      if ((!s.copied || raw_captures(s, kinds<First>.data(), pattern_of<First>.count)) &&
          captured<First, Count>(s, sink)) [[likely]]
        return true;
    } else if (answer<First, Count>(s, sink)) [[likely]] {
      return true;
    }
    return miss<N>(s, sink, p, n);
  }

  // Node N.
  template <u16 N, class Sink>
  static bool go(state& s, Sink& sink, const char* p, std::size_t n) {
    static constexpr tree_node nd = tree.nodes[N];
    if constexpr (nd.kind == node_kind::compare) {
      static constexpr tree_node next = tree.nodes[nd.next];
      constexpr bool ends = next.only_ends();
      constexpr bool given = N == 0 && nd.size == 1; // the path's first '/'
      if constexpr (ends) {
        if ((!nd.exact && n != nd.size) || !equals_text<texts, nd.at, nd.size>(p))
          return miss<N>(s, sink, p, n);
        return leaf<nd.next, next.first_end, next.ends>(s, sink, p, n);
      } else {
        if constexpr (!given)
          if ((nd.known < nd.size && n < nd.size) || !equals_text<texts, nd.at, nd.size>(p))
            return miss<N>(s, sink, p, n);
        return go<nd.next>(s, sink, p + nd.size, n - nd.size);
      }
    } else if constexpr (nd.kind == node_kind::length) {
      return switch_on<N, 0>(s, sink, p, n, n);
    } else if constexpr (nd.kind == node_kind::byte) {
      if constexpr (nd.known < nd.size)
        if (n < nd.size)
          return miss<N>(s, sink, p, n);
      return switch_on<N, 0>(s, sink, p, n, static_cast<unsigned char>(p[nd.at]));
    } else if constexpr (nd.kind == node_kind::split) {
      return go<nd.next>(s, sink, p, n);
    } else {
      if constexpr (nd.ends > 0) {
        static_assert(nd.rests == 0); // a catch-all follows a '/', where no path of these ends
        if (n == 0)
          return leaf<N, nd.first_end, nd.ends>(s, sink, p, n);
      }
      constexpr way first = nd.after(way::none);
      if constexpr (nd.after(first) != way::none)
        s.at[nd.segment] = p;
      return take_way<N, first>(s, sink, p, n);
    }
  }

  // A switch's cases, `switch_cases` in one function and the others after its default. A
  // case the node does not have is labeled with a value that no path has.
  static constexpr std::size_t switch_cases = 64;
  template <u16 N, std::size_t I>
  static constexpr std::size_t label =
      I < tree.nodes[N].keys
          ? tree.keys[tree.nodes[N].first_key + (I < tree.nodes[N].keys ? I : 0)].value
          : ~std::size_t{0} - I;
  template <u16 N, std::size_t I, class Sink>
  [[gnu::always_inline]] static bool take_case(state& s, Sink& sink, const char* p, std::size_t n) {
    if constexpr (I < tree.nodes[N].keys)
      return go<tree.keys[tree.nodes[N].first_key + I].node>(s, sink, p, n);
    else
      __builtin_unreachable();
  }
#define VTR_WEB_CASE(i)                                                                            \
  case label<N, From + (i)>:                                                                       \
    return take_case<N, From + (i)>(s, sink, p, n);
#define VTR_WEB_CASES_4(i)                                                                         \
  VTR_WEB_CASE(i) VTR_WEB_CASE((i) + 1) VTR_WEB_CASE((i) + 2) VTR_WEB_CASE((i) + 3)
#define VTR_WEB_CASES_16(i)                                                                        \
  VTR_WEB_CASES_4(i) VTR_WEB_CASES_4((i) + 4) VTR_WEB_CASES_4((i) + 8) VTR_WEB_CASES_4((i) + 12)
  template <u16 N, std::size_t From, class Sink>
  [[gnu::always_inline]] static bool switch_on(state& s, Sink& sink, const char* p, std::size_t n,
                                               std::size_t value) {
    constexpr std::size_t cases = tree.nodes[N].keys - From;
    if constexpr (cases <= 4) {
      switch (value) {
        VTR_WEB_CASES_4(0)
      default:
        return miss<N>(s, sink, p, n);
      }
    } else if constexpr (cases <= 16) {
      switch (value) {
        VTR_WEB_CASES_16(0)
      default:
        return miss<N>(s, sink, p, n);
      }
    } else {
      switch (value) {
        VTR_WEB_CASES_16(0)
        VTR_WEB_CASES_16(16)
        VTR_WEB_CASES_16(32)
        VTR_WEB_CASES_16(48)
      default:
        if constexpr (cases > switch_cases)
          return switch_on<N, From + switch_cases>(s, sink, p, n, value);
        else
          return miss<N>(s, sink, p, n);
      }
    }
  }
#undef VTR_WEB_CASES_16
#undef VTR_WEB_CASES_4
#undef VTR_WEB_CASE

  // The places that search for the end of a boolean's or a text's segment: over
  // `max_inline_scans` of them share one function, which costs a hit a few instructions and
  // saves a large table kilobytes (decision 0259).
  static constexpr std::size_t max_inline_scans = 24;
  static constexpr std::size_t scans = [] {
    std::size_t count = 0;
    for (u16 n = 0; n < tree.node_count; ++n)
      count += (tree.nodes[n].has(way::boolean) ? 1 : 0) + (tree.nodes[n].has(way::any) ? 1 : 0);
    return count;
  }();

  // The way W on from place N, or those after it.
  template <u16 N, way W, class Sink>
  static bool take_way(state& s, Sink& sink, const char* p, std::size_t n) {
    static constexpr tree_node nd = tree.nodes[N];
    if constexpr (W == way::none) {
      return miss<N>(s, sink, p, n);
    } else if constexpr (W == way::text) {
      return go<nd.text>(s, sink, p, n);
    } else if constexpr (W == way::rest) {
      if (holds_percent(p, n)) [[unlikely]] {
        s.escaped = true;
        if constexpr (nd.others_before(W))
          if (!s.copied)
            return from_start(s, sink);
      }
      s.rest = {p, n};
      return leaf<N, nd.first_rest, nd.rests>(s, sink, p, n);
    } else if constexpr (W == way::digits || W == way::signed_digits) {
      std::size_t end = W == way::signed_digits && n != 0 && *p == '-' ? 1 : 0;
      const std::size_t from = end;
      while (end < n && is_digit(p[end]))
        ++end;
      if (end == from) // what follows a number is seen after it: the path's end or a '/'
        return take_way<N, nd.after(W)>(s, sink, p, n);
      s.caps[nd.segment] = {p, end};
      return go<nd.child(W)>(s, sink, p + end, n - end);
    } else {
      if (n == 0)
        return take_way<N, nd.after(W)>(s, sink, p, n);
      constexpr bool before = steps.before[N] >= 7;
      bool percent = false;
      std::size_t end = 0;
      if constexpr (scans > max_inline_scans)
        end = shared_segment_end<before>(p, n, percent);
      else
        end = segment_end<before>(p, n, percent);
      if (!syntax_ok(W == way::boolean ? seg_kind::boolean : seg_kind::text, {p, end}))
        return take_way<N, nd.after(W)>(s, sink, p, n);
      if (percent) [[unlikely]] {
        s.escaped = true;
        if constexpr (nd.others_before(W))
          if (!s.copied)
            return from_start(s, sink);
      }
      s.caps[nd.segment] = {p, end};
      return go<nd.child(W)>(s, sink, p + end, n - end);
    }
  }

  // The last step of every miss.
  template <class Sink>
  [[gnu::noinline]] static bool nothing_left(state& s, Sink& sink) {
    if (s.copied || !holds_percent(s.path, static_cast<std::size_t>(s.end - s.path)))
      return false;
    return from_start(s, sink);
  }

  // The characters of the longest literal segment, and of "false" at least: a segment of
  // the copy that is cut after one more is no text of the table and no boolean. (A number's
  // digits are checked in the request.)
  static constexpr std::size_t longest = [] {
    std::size_t size = 5;
    for (const route_info& r : T::infos)
      for (std::size_t i = 0; i < r.pat.count; ++i)
        if (r.pat.segs[i].kind == seg_kind::literal && r.pat.segs[i].text.size() > size)
          size = r.pat.segs[i].text.size();
    return size;
  }();
  // The walk again, over the copy. What the first one's refusals said stays: a route that
  // refused a path with a '%' had it in captures that were the first way tried, so nothing
  // comes before that route over the copy either, and it is the first to refuse again.
  template <class Sink>
  VTR_WEB_RARE static bool from_start(state& s, Sink& sink) {
    char copy[(T::segments + 1) * (longest + 2)];
    const char* const copy_end = decode_unreserved(s.path, s.end, copy, longest, T::segments);
    s.path_end = s.end;
    s.end = copy_end;
    s.escaped = true;
    s.copied = true;
    return go<0>(s, sink, copy, static_cast<std::size_t>(copy_end - copy));
  }

  // The kinds of the segments of the routes ids[First...].
  template <u16 First>
  static constexpr auto kinds = [] {
    std::array<seg_kind, T::segments> out{};
    for (std::size_t i = 0; i < pattern_of<First>.count; ++i)
      out[i] = pattern_of<First>.segs[i].kind;
    return out;
  }();
  // The answer after a walk over the copy: one function for every leaf.
  template <class Sink>
  VTR_WEB_RARE static bool recaptured(state& s, Sink& sink, const seg_kind* of, std::size_t count,
                                      bool (*answer_of)(state&, Sink&)) {
    return raw_captures(s, of, count) && answer_of(s, sink);
  }
  // Takes the captures of a pattern with the segments of[0, count), which the copy matched,
  // from the request: false when one has not its kind's syntax there ("%31" is no number).
  VTR_WEB_RARE static bool raw_captures(state& s, const seg_kind* of, std::size_t count) noexcept {
    const char* p = s.path;
    for (std::size_t i = 0; i < count; ++i) {
      const char* const from = ++p; // past the '/'
      if (of[i] == seg_kind::rest) {
        s.rest = {from, static_cast<std::size_t>(s.path_end - from)};
        break;
      }
      while (p != s.path_end && *p != '/')
        ++p;
      if (of[i] == seg_kind::literal)
        continue;
      const std::string_view text{from, static_cast<std::size_t>(p - from)};
      if (!raw_syntax_ok(of[i], text))
        return false;
      s.caps[i] = text;
    }
    return true;
  }
  // syntax_ok (pattern.hpp), with code for the kinds this table has.
  static constexpr bool has_kind(seg_kind kind) noexcept {
    for (const route_info& r : T::infos)
      for (std::size_t i = 0; i < r.pat.count; ++i)
        if (r.pat.segs[i].kind == kind)
          return true;
    return false;
  }
  static bool raw_syntax_ok(seg_kind kind, std::string_view text) noexcept {
    if (kind == seg_kind::text)
      return !text.empty();
    if constexpr (has_kind(seg_kind::boolean))
      if (kind == seg_kind::boolean)
        return syntax_ok(seg_kind::boolean, text);
    if constexpr (has_kind(seg_kind::signed_digits))
      if (kind == seg_kind::signed_digits)
        return syntax_ok(seg_kind::signed_digits, text);
    return all_digits(text);
  }
};

} // namespace vtr::web::detail
