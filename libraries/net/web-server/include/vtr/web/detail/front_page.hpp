// The page that a person sees who types a server's name and nothing behind it (vtr/web/serve.hpp).
// When no route of the table takes GET /, the server adds one, which leads to the table's first
// page: 302 with its path (RFC 9110 15.4.3). A page is a GET without a parameter, without a
// predicate, without a stream, and not behind a web::filter, which may refuse whoever comes. All
// of it is found out while compiling: a table that has a front page of its own, or no page to
// lead to, is served as it is, and so is that of a program with an answer_refusal.
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/http/handler.hpp>
#include <vtr/web/filters.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/routes.hpp>

namespace vtr::web::detail {

// A route's whole path: the prefixes of its groups, then its own.
struct page_path {
  // Each has a segment or more, of which a pattern has 16 at the most.
  std::string_view parts[18];
  std::size_t count = 0;
  bool filtered = false; // a filter stands before it

  consteval void add(std::string_view part) {
    if (!part.empty())
      parts[count++] = part;
  }
  [[nodiscard]] consteval std::size_t size() const {
    std::size_t all = 0;
    for (std::size_t i = 0; i < count; ++i)
      all += parts[i].size();
    return all;
  }
  template <std::size_t N>
  [[nodiscard]] consteval std::array<char, N> text() const {
    std::array<char, N> out{};
    std::size_t at = 0;
    for (std::size_t i = 0; i < count; ++i)
      for (const char c : parts[i])
        out[at++] = c;
    return out;
  }
  [[nodiscard]] consteval bool has_parameter() const {
    for (std::size_t i = 0; i < count; ++i)
      if (parts[i].find('{') != std::string_view::npos)
        return true;
    return false;
  }
  // Whether it takes a request for "/": it is that, or a "{name...}" for all that there is.
  [[nodiscard]] consteval bool takes_front() const {
    if (size() == 1)
      return true;
    return count != 0 && parts[0].starts_with("/{") && parts[0].ends_with("...}") &&
           parts[0].find('/', 1) == std::string_view::npos;
  }
};

// What a walk through a table finds.
struct found_pages {
  page_path first;
  bool has_first = false;
  bool has_front = false;
};

// The table that a type derived from one is, as web's own router sees it.
template <class... Items>
routes<Items...> table_behind(const routes<Items...>&);
template <fixed_string Prefix, class... Items>
group<Prefix, Items...> table_behind(const group<Prefix, Items...>&);

// Looks at an item of a table, in the order in which the table has them.
template <class Item>
struct page_walk {
  static consteval void look(const page_path& above, found_pages& out) {
    page_walk<decltype(table_behind(std::declval<const Item&>()))>::look(above, out);
  }
};
template <class... Items>
struct page_walk<routes<Items...>> {
  static consteval void look(const page_path& above, found_pages& out) {
    (page_walk<Items>::look(above, out), ...);
  }
};
template <fixed_string Prefix, class... Items>
struct page_walk<group<Prefix, Items...>> {
  static consteval void look(page_path above, found_pages& out) {
    above.add(Prefix.view());
    (page_walk<Items>::look(above, out), ...);
  }
};
// It stands before the routes of its group.
template <auto Fn>
struct page_walk<filter<Fn>> {
  static consteval void look(page_path& group, found_pages&) { group.filtered = true; }
};
template <fixed_string Method, fixed_string Path, auto Handler, route_option... Options>
struct page_walk<route<Method, Path, Handler, Options...>> {
  static consteval void look(page_path above, found_pages& out) {
    above.add(Path.view());
    const bool gets = Method.view() == "GET";
    if (gets || Method.view() == "HEAD")
      out.has_front |= above.takes_front();
    // The handler of web::events has its function in a member of this name.
    constexpr bool streams = requires { decltype(Handler)::stream; };
    if (gets && !out.has_first && !streams && sizeof...(Options) == 0 && !above.has_parameter() &&
        !above.filtered) {
      out.first = above;
      out.has_first = true;
    }
  }
};

template <class Api>
inline constexpr found_pages pages_in = []() consteval {
  found_pages out;
  page_walk<Api>::look({}, out);
  return out;
}();

template <class Api>
inline constexpr auto first_page_text =
    pages_in<Api>.first.template text<pages_in<Api>.first.size()>();
template <class Api>
inline constexpr std::string_view first_page{first_page_text<Api>.data(),
                                             first_page_text<Api>.size()};

// The front page that the server adds.
template <class Api>
void lead_to_first_page(http::response& rs) {
  rs.status = 302;
  (void)rs.add_field("Location", first_page<Api>);
  (void)rs.write("The page is at ");
  (void)rs.write(first_page<Api>);
  (void)rs.write("\n");
}
template <class Api>
struct with_front_page : routes<Api, get<"/", lead_to_first_page<Api>>> {};

// With the types of the program's state objects. One that is a web::refusal_handler says in its own
// form that there is nothing at "/": other programs read that, and would follow a 302.
template <class Api, class... State>
inline constexpr bool needs_front_page =
    pages_in<Api>.has_first && !pages_in<Api>.has_front && !(refusal_handler<State> || ...);
// The table that is served for `Api`.
template <class Api, class... State>
using served_table = std::conditional_t<needs_front_page<Api, State...>, with_front_page<Api>, Api>;

// What stands behind the server's address in its lines, so that whoever opens it sees a page: "/",
// or the first page, if that leaves the line readable.
inline constexpr std::size_t most_of_a_page = 40;
template <class Api, class... State>
consteval std::string_view opened_at() {
  if constexpr (needs_front_page<Api, State...>)
    if constexpr (first_page<Api>.size() <= most_of_a_page)
      return first_page<Api>;
  return "/";
}

} // namespace vtr::web::detail
