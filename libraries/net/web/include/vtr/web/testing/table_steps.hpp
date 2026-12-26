// How the router tells the routes of a table apart, for a test or a picture: the tree that the
// compiler made (detail/tree.hpp, decision 0259), walked from its root to each route. For a
// hosted program: it allocates and recurses. The steps are those of a path without escapes; one
// with a '%' may be walked a second time, decoded, by the same tree.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/web/detail/table.hpp>
#include <vtr/web/routes.hpp>

namespace vtr::web::testing {

// What is read of a path from its start, or from a capture's end, to the next capture or the
// path's end. Characters are counted from the section's first. A route that ends with a capture
// has a last section with nothing in it: the path's end.
struct path_section {
  // The section's, where a switch asks for it. With 0 none does, and the length of a text that
  // ends its path is compared together with the text.
  std::size_t length = 0;
  // The fewest characters that the path must have from here on for any of them to be looked at,
  // or for the text to be compared. With 0 enough of them are known to be there, or the text's
  // length is compared as above.
  std::size_t at_least = 0;
  std::vector<std::size_t> looked_at; // the characters that a switch reads, in that order
  std::string text;                   // what is compared
  std::string_view capture;           // what follows: digits, signed, boolean, text, rest; or none
};

// The way to one route.
struct route_steps {
  std::size_t route = 0; // its place in the table
  std::string_view method;
  std::vector<path_section> sections;
};

namespace steps_detail {

template <class Table>
void walk(std::uint16_t at, const std::vector<path_section>& way, std::vector<route_steps>& out) {
  const detail::tree_node& node = Table::tree.nodes[at];
  const std::size_t before = way.back().text.size();
  const auto found = [&](std::size_t id, std::string_view capture) {
    const std::size_t route = Table::tree.ids[id];
    out.push_back({route, Table::infos[route].method, way});
    out.back().sections.back().capture = capture;
  };
  switch (node.kind) {
  case detail::node_kind::compare: {
    auto on = way;
    if (node.known < node.size && !Table::tree.nodes[node.next].only_ends())
      on.back().at_least = before + node.size;
    on.back().text.append(Table::tree.code + node.at, node.size);
    walk<Table>(node.next, on, out);
    break;
  }
  case detail::node_kind::length:
  case detail::node_kind::byte:
    for (std::size_t k = 0; k < node.keys; ++k) {
      const detail::tree_key& key = Table::tree.keys[node.first_key + k];
      auto on = way;
      if (node.kind == detail::node_kind::length) {
        on.back().length = key.value; // nothing is compared before such a switch
      } else {
        if (node.known < node.size)
          on.back().at_least = before + node.size;
        on.back().looked_at.push_back(before + node.at);
      }
      walk<Table>(key.node, on, out);
    }
    break;
  case detail::node_kind::split:
    walk<Table>(node.next, way, out);
    walk<Table>(node.other, way, out);
    break;
  case detail::node_kind::place: {
    for (std::size_t i = 0; i < node.ends; ++i)
      found(node.first_end + i, "");
    if (node.text != detail::no_node)
      walk<Table>(node.text, way, out);
    constexpr std::string_view kinds[detail::capture_kinds] = {"digits", "signed", "boolean",
                                                               "text"};
    for (std::size_t k = 0; k < detail::capture_kinds; ++k)
      if (node.capture[k] != detail::no_node) {
        auto on = way;
        on.back().capture = kinds[k];
        on.emplace_back();
        walk<Table>(node.capture[k], on, out);
      }
    for (std::size_t i = 0; i < node.rests; ++i)
      found(node.first_rest + i, "rest");
    break;
  }
  }
}

} // namespace steps_detail

// The way to each route of `Routes`, a web::routes. What the router tries first is first; the
// cases of one switch, of which a path takes one at most, are in the tree's order.
template <class Routes>
std::vector<route_steps> steps_of_routes() {
  std::vector<route_steps> out;
  steps_detail::walk<detail::table<Routes>>(0, {path_section{}}, out);
  return out;
}

} // namespace vtr::web::testing
