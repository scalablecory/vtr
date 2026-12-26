// How the matcher (match.hpp) tells a table's paths apart, worked out while compiling
// (decision 0259). A path is a string of characters here, a capture in it one character that
// no path holds. It is taken in sections: the text up to the next capture or to the path's
// end, then the capture, then the next section.
//
// Of the texts that may follow one place, those that end their path are told apart first: by
// the length that is left, then, among those of one length, by the byte with the most
// different values; what remains is compared once, whole. The texts with a capture after
// them follow, told apart by such a byte within the shortest of them. A tree of four kinds
// of node says so, and match.hpp makes a function of each.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/web/detail/pattern.hpp>

namespace vtr::web::detail {

// A route as the tree and the overlap check (overlap.hpp) see it.
struct route_info {
  std::string_view method, path; // the method and the full pattern
  std::uint64_t method_hash = 0; // text_hash(method)
  pattern pat{};
  predicate_info preds[max_predicates]{};
  std::uint8_t npreds = 0;
  std::int8_t accept = -1; // the index of its accepts predicate, or -1
};

enum class node_kind : std::uint8_t {
  compare, // a text, compared whole, and the place after it
  length,  // a switch on the length that is left
  byte,    // a switch on one byte
  split,   // the texts that end their path, else those with a capture after them
  place,   // where every text before is compared: the routes that end here and the ways on
};

// The ways on from a place, in the order they are tried.
enum class way : std::uint8_t {
  none,
  text,
  digits, // the captures, in seg_kind's order
  signed_digits,
  boolean,
  any,
  rest, // a catch-all
};

// A node; a field that names no kind belongs to every kind.
struct tree_node {
  node_kind kind = node_kind::place;
  std::uint16_t known = 0;               // the fewest characters left here
  std::uint32_t at = 0;                  // compare: its text in `code`; byte: which one after here
  std::uint16_t size = 0;                // compare: the text's; byte: the characters it asks for
  bool exact = false;                    // compare: a switch on the length has checked it
  std::uint16_t first_key = 0, keys = 0; // length, byte: its cases in `keys`
  std::uint16_t next = no_node;          // compare: the place; split: the texts that end
  std::uint16_t other = no_node;         // split: the texts with a capture after them
  // A place: the routes that end here and those that take the rest, as ranges of `ids`; its
  // text and captures; the segment a capture here is; and whether other ways were tried
  // before the walk came here, at the places above.
  std::uint16_t first_end = 0, ends = 0, first_rest = 0, rests = 0;
  std::uint16_t text = no_node;
  std::uint16_t capture[capture_kinds] = {no_node, no_node, no_node, no_node};
  std::uint8_t segment = 0;
  bool others_above = false;

  [[nodiscard]] constexpr bool has(way w) const noexcept {
    switch (w) {
    case way::none:
      return false;
    case way::text:
      return text != no_node;
    case way::rest:
      return rests != 0;
    default:
      return child(w) != no_node;
    }
  }
  // The node after a capture's way.
  [[nodiscard]] constexpr std::uint16_t child(way w) const noexcept {
    return capture[static_cast<std::size_t>(w) - static_cast<std::size_t>(way::digits)];
  }
  // The way tried after `w`, or none.
  [[nodiscard]] constexpr way after(way w) const noexcept {
    for (auto i = static_cast<std::uint8_t>(w); i < static_cast<std::uint8_t>(way::rest);)
      if (has(static_cast<way>(++i)))
        return static_cast<way>(i);
    return way::none;
  }
  // Whether some way comes before `w`, one of this place's, here or at a place above. Such a
  // way may match a path with its escapes decoded that it does not match as it stands: a text
  // here, or one behind an earlier capture.
  [[nodiscard]] constexpr bool others_before(way w) const noexcept {
    return others_above || after(way::none) != w;
  }
  // Whether a path can only end at this place.
  [[nodiscard]] constexpr bool only_ends() const noexcept {
    return kind == node_kind::place && after(way::none) == way::none;
  }
};

// One case of a switch.
struct tree_key {
  std::size_t value = 0;
  std::uint16_t node = no_node;
};

// The tree of a table of `Routes` routes with `Captures` captures and `Chars` characters of
// patterns in all. A place ends a route or a capture of it; each has at most one compare
// before it, and as many inner nodes at most tell the compares apart.
template <std::size_t Routes, std::size_t Captures, std::size_t Chars>
struct path_tree {
  static constexpr std::size_t places = Routes + Captures;
  tree_node nodes[3 * places + 1]{}; // the root first, a node before those below it
  tree_key keys[2 * places + 1]{};
  std::uint16_t ids[Routes]{}; // route indices, by place, in declaration order
  std::uint16_t node_count = 0, key_count = 0;
  // Each route's path as a string (code[off, off + len)): a capture is 0x80 + its seg_kind.
  char code[Chars]{};
  std::uint32_t off[Routes]{};
  std::uint16_t len[Routes]{};

  [[nodiscard]] constexpr unsigned char code_at(std::uint16_t route, std::size_t i) const {
    return static_cast<unsigned char>(code[off[route] + i]);
  }
};

// Builds a path_tree: each function orders a range of `ids`, whose routes have all matched
// the same characters so far, and makes the nodes for them.
template <std::size_t Routes, std::size_t Captures, std::size_t Chars>
struct tree_builder {
  using u16 = std::uint16_t;
  static_assert(3 * (Routes + Captures) < no_node,
                "web: the patterns of one table have too many captures");

  // Where the walk is: `pos` characters of every route's pattern are matched, `slashes` of
  // them '/'; at least `known` characters of the path are left.
  struct where {
    u16 pos = 0;
    u16 known = 0;
    std::uint8_t slashes = 0;
    bool others_above = false; // of a place reached from here (tree_node)
  };

  path_tree<Routes, Captures, Chars> out{};
  u16 text_size[Routes]{}; // by route: its text from the place being looked at
  bool ends[Routes]{};     // by route: whether that text ends the path

  constexpr void encode(const route_info (&infos)[Routes]) {
    std::uint32_t end = 0;
    for (u16 r = 0; r < Routes; ++r) {
      const pattern& pat = infos[r].pat;
      out.ids[r] = r;
      out.off[r] = end;
      if (pat.count == 0)
        out.code[end++] = '/';
      for (std::uint8_t d = 0; d < pat.count; ++d) {
        out.code[end++] = '/';
        if (pat.segs[d].kind == seg_kind::literal)
          for (const char c : pat.segs[d].text)
            out.code[end++] = c;
        else
          out.code[end++] = static_cast<char>(0x80 + static_cast<int>(pat.segs[d].kind));
      }
      out.len[r] = static_cast<u16>(end - out.off[r]);
    }
  }

  // Orders ids[lo, hi) by class_of(route), stably: class c is ids[from[c], from[c + 1]).
  template <class ClassOf>
  constexpr void partition(u16 lo, u16 hi, u16* from, std::size_t classes, ClassOf class_of) {
    u16 sorted[Routes]{};
    u16 put[Routes + 8]{};
    for (u16 i = lo; i < hi; ++i)
      ++put[class_of(out.ids[i])];
    u16 sum = lo;
    for (std::size_t c = 0; c < classes; ++c) {
      from[c] = sum;
      sum = static_cast<u16>(sum + put[c]);
      put[c] = from[c];
    }
    from[classes] = sum;
    for (u16 i = lo; i < hi; ++i)
      sorted[put[class_of(out.ids[i])]++] = out.ids[i];
    for (u16 i = lo; i < hi; ++i)
      out.ids[i] = sorted[i];
  }

  // The place that every route of ids[lo, hi) has reached.
  constexpr u16 place(u16 lo, u16 hi, where w) {
    u16 from[8]{}; // those that end here, the texts, the captures by kind, the catch-alls
    partition(lo, hi, from, 7, [&](u16 r) -> std::size_t {
      if (w.pos == out.len[r])
        return 0;
      const unsigned char c = out.code_at(r, w.pos);
      return c < 0x80 ? 1 : std::size_t{c} - 0x80 + 1;
    });
    if (from[1] == lo && from[2] == hi)
      return texts(lo, hi, w);
    const u16 id = out.node_count++;
    tree_node nd{};
    nd.kind = node_kind::place;
    nd.known = w.known;
    nd.segment = static_cast<std::uint8_t>(w.slashes - 1);
    nd.first_end = lo;
    nd.ends = static_cast<u16>(from[1] - from[0]);
    nd.first_rest = from[6];
    nd.rests = static_cast<u16>(from[7] - from[6]);
    nd.others_above = w.others_above;
    if (from[2] != from[1]) {
      where on = w;
      if (nd.ends != 0)
        on.known = 1; // a path that ends here goes no further
      nd.text = texts(from[1], from[2], on);
    }
    for (std::size_t k = 0; k < capture_kinds; ++k)
      if (from[k + 3] != from[k + 2])
        nd.capture[k] = place(from[k + 2], from[k + 3],
                              {.pos = static_cast<u16>(w.pos + 1),
                               .known = 0,
                               .slashes = w.slashes,
                               .others_above = w.others_above || from[k + 2] != from[1]});
    out.nodes[id] = nd;
    return id;
  }

  // Sets text_size and ends for ids[lo, hi).
  constexpr void measure(u16 lo, u16 hi, u16 pos) {
    for (u16 i = lo; i < hi; ++i) {
      const u16 r = out.ids[i];
      u16 end = pos;
      while (end < out.len[r] && out.code_at(r, end) < 0x80)
        ++end;
      text_size[r] = static_cast<u16>(end - pos);
      ends[r] = end == out.len[r];
    }
  }

  // The texts that follow a place, none of them compared yet.
  constexpr u16 texts(u16 lo, u16 hi, where w) {
    measure(lo, hi, w.pos);
    u16 from[3]{};
    partition(lo, hi, from, 2, [&](u16 r) -> std::size_t { return ends[r] ? 0 : 1; });
    if (from[1] == lo || from[1] == hi)
      return tell_apart(lo, hi, w, false);
    const u16 id = out.node_count++;
    tree_node nd{};
    nd.kind = node_kind::split;
    nd.next = tell_apart(lo, from[1], w, false);
    measure(from[1], hi, w.pos);
    where captures = w;
    captures.others_above = true; // the texts that end
    nd.other = tell_apart(from[1], hi, captures, false);
    out.nodes[id] = nd;
    return id;
  }

  // How many different values byte `at` of the texts of ids[lo, hi) has.
  constexpr int values_of(u16 lo, u16 hi, std::size_t at) const {
    bool seen[256]{};
    int count = 0;
    for (u16 i = lo; i < hi; ++i) {
      bool& one = seen[out.code_at(out.ids[i], at)];
      count += one ? 0 : 1;
      one = true;
    }
    return count;
  }

  constexpr u16 compare(u16 lo, u16 hi, where w, u16 size, bool exact) {
    const u16 id = out.node_count++;
    tree_node nd{};
    nd.kind = node_kind::compare;
    nd.known = w.known;
    nd.at = out.off[out.ids[lo]] + w.pos;
    nd.size = size;
    nd.exact = exact;
    for (u16 i = 0; i < size; ++i)
      w.slashes = static_cast<std::uint8_t>(w.slashes + (out.code[nd.at + i] == '/' ? 1 : 0));
    w.pos = static_cast<u16>(w.pos + size);
    w.known = static_cast<u16>(w.known > size ? w.known - size : 0);
    nd.next = place(lo, hi, w);
    out.nodes[id] = nd;
    return id;
  }

  // The nodes that tell the texts of ids[lo, hi) apart, which all end their path or all
  // have a capture after them; `exact` when a switch on the length is above.
  constexpr u16 tell_apart(u16 lo, u16 hi, where w, bool exact) {
    const u16 first = out.ids[lo];
    u16 least = text_size[first], common = text_size[first];
    bool one_size = true, one_text = true;
    for (u16 i = lo; i < hi; ++i) {
      const u16 r = out.ids[i];
      least = text_size[r] < least ? text_size[r] : least;
      one_size &= text_size[r] == text_size[first];
      u16 same = 0;
      while (same < common && same < text_size[r] &&
             out.code_at(r, std::size_t{w.pos} + same) ==
                 out.code_at(first, std::size_t{w.pos} + same))
        ++same;
      common = same;
    }
    for (u16 i = lo; i < hi; ++i)
      one_text &= text_size[out.ids[i]] == common;
    const bool fixed = ends[first];
    if (one_text || (common == least && !fixed))
      return compare(lo, hi, w, common, exact);
    tree_node nd{};
    nd.known = w.known;
    nd.kind = fixed && !one_size ? node_kind::length : node_kind::byte;
    if (nd.kind == node_kind::byte) {
      nd.size = least;
      int best = 0;
      for (u16 at = common; at < least; ++at)
        if (const int values = values_of(lo, hi, std::size_t{w.pos} + at); values > best) {
          best = values;
          nd.at = at;
        }
    }
    return branch(lo, hi, w, nd, exact);
  }

  // A switch: its cases in the order of first appearance.
  constexpr u16 branch(u16 lo, u16 hi, where w, tree_node nd, bool exact) {
    const u16 id = out.node_count++;
    const bool by_length = nd.kind == node_kind::length;
    std::size_t values[Routes]{};
    u16 class_of[Routes]{};
    u16 count = 0;
    for (u16 i = lo; i < hi; ++i) {
      const u16 r = out.ids[i];
      const std::size_t value =
          by_length ? text_size[r] : out.code_at(r, std::size_t{w.pos} + nd.at);
      u16 c = 0;
      while (c < count && values[c] != value)
        ++c;
      if (c == count)
        values[count++] = value;
      class_of[r] = c;
    }
    u16 from[Routes + 1]{};
    partition(lo, hi, from, count, [&](u16 r) -> std::size_t { return class_of[r]; });
    nd.first_key = out.key_count;
    nd.keys = count;
    out.key_count = static_cast<u16>(out.key_count + count);
    for (u16 c = 0; c < count; ++c) {
      measure(from[c], from[c + 1], w.pos);
      where in = w;
      if (by_length)
        in.known = static_cast<u16>(values[c]);
      else if (in.known < nd.size)
        in.known = nd.size;
      out.keys[nd.first_key + c] = {values[c],
                                    tell_apart(from[c], from[c + 1], in, exact || by_length)};
    }
    out.nodes[id] = nd;
    return id;
  }
};

// The tree of the routes `infos`. The path has a first character, its '/'.
template <std::size_t Captures, std::size_t Chars, std::size_t Routes>
constexpr path_tree<Routes, Captures, Chars> build_tree(const route_info (&infos)[Routes]) {
  tree_builder<Routes, Captures, Chars> build{};
  build.encode(infos);
  build.place(0, Routes, {.pos = 0, .known = 1, .slashes = 0, .others_above = false});
  return build.out;
}

// Where a node's miss goes on: another way on from the place `node`, or, with no way, the
// second child of the split `node`; no_node when nothing is left to try.
struct next_try {
  std::uint16_t node = no_node;
  way at = way::none;
};

// By node: where its miss goes on, and the fewest characters of a path before it.
template <std::size_t Nodes>
struct tree_steps {
  next_try miss[Nodes]{};
  std::uint16_t before[Nodes]{};
};

// A node is before those below it: one pass.
template <std::size_t Routes, std::size_t Captures, std::size_t Chars>
constexpr auto steps_of(const path_tree<Routes, Captures, Chars>& tree) {
  tree_steps<3 * (Routes + Captures) + 1> out{};
  for (std::uint16_t n = 0; n < tree.node_count; ++n) {
    const tree_node& nd = tree.nodes[n];
    const auto child = [&](std::uint16_t node, next_try miss, std::size_t more) {
      out.miss[node] = miss;
      out.before[node] = static_cast<std::uint16_t>(out.before[n] + more);
    };
    switch (nd.kind) {
    case node_kind::compare:
      child(nd.next, out.miss[n], nd.size);
      break;
    case node_kind::length:
    case node_kind::byte:
      for (std::uint16_t k = 0; k < nd.keys; ++k)
        child(tree.keys[nd.first_key + k].node, out.miss[n], 0);
      break;
    case node_kind::split:
      child(nd.next, {n, way::none}, 0);
      child(nd.other, out.miss[n], 0);
      break;
    case node_kind::place:
      for (way w = nd.after(way::none); w != way::none && w != way::rest; w = nd.after(w)) {
        const way then = nd.after(w);
        child(w == way::text ? nd.text : nd.child(w),
              then == way::none ? out.miss[n] : next_try{n, then}, w == way::text ? 0 : 1);
      }
      break;
    }
  }
  return out;
}

} // namespace vtr::web::detail
