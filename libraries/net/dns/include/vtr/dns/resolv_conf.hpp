// The name servers of a resolver configuration file's text, in the format of resolv.conf(5)
// (the file itself is the host's: a composition reads it and passes the text): each
// `nameserver ADDRESS` line names one server, asked in the file's order. Other keywords
// (search, domain, options, sortlist) are not read; a line whose first non-blank character
// is `#` or `;` is a comment. Into IPv4 addresses, an IPv6 server or an address that does
// not parse is skipped; into IPv6 ones (for a dual-stack resolver), every server, an IPv4
// one mapped (::ffff:a.b.c.d), except a link-local one (with its `%zone` it does not parse;
// without one it names no interface) and one that does not parse. Past `out`'s size the
// rest are dropped. The text is untrusted (any file a user can write): the parser reads it
// once, bounded by its size, and never throws.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>

namespace vtr::dns {

namespace detail {
// Calls `take(word)` with each nameserver line's address word, in order, until it returns
// false.
template <class Take>
constexpr void for_each_nameserver(std::string_view text, Take take) noexcept {
  constexpr auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
  while (!text.empty()) {
    const std::size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    while (!line.empty() && blank(line.front()))
      line.remove_prefix(1);
    constexpr std::string_view keyword = "nameserver";
    if (!line.starts_with(keyword) || line.size() == keyword.size() || !blank(line[keyword.size()]))
      continue; // a comment, another keyword, or not this one
    line.remove_prefix(keyword.size());
    while (!line.empty() && blank(line.front()))
      line.remove_prefix(1);
    std::size_t word = 0;
    while (word < line.size() && !blank(line[word]) && line[word] != '#' && line[word] != ';')
      ++word;
    if (!take(line.substr(0, word)))
      return;
  }
}
} // namespace detail

// Whether `text` has a nameserver line at all, with an address that is of use or not. Without
// one, resolv.conf(5) says, the server is this machine.
constexpr bool names_a_server(std::string_view text) noexcept {
  bool any = false;
  detail::for_each_nameserver(text, [&](std::string_view) {
    any = true;
    return false;
  });
  return any;
}

// Fills `out` with the IPv4 name servers in `text`, in order: how many.
constexpr std::size_t parse_resolv_conf(std::string_view text,
                                        std::span<io::ipv4_address> out) noexcept {
  std::size_t count = 0;
  detail::for_each_nameserver(text, [&](std::string_view word) {
    const auto address = io::parse_ipv4(word);
    if (!address)
      return true; // IPv6, or not an address
    if (count == out.size())
      return false;
    out[count++] = *address;
    return true;
  });
  return count;
}

// Fills `out` with the name servers in `text` of either family, in order, IPv4 ones mapped
// and link-local ones skipped: how many.
constexpr std::size_t parse_resolv_conf(std::string_view text,
                                        std::span<io::ipv6_address> out) noexcept {
  std::size_t count = 0;
  detail::for_each_nameserver(text, [&](std::string_view word) {
    std::optional<io::ipv6_address> address;
    if (const auto v4 = io::parse_ipv4(word))
      address = io::ipv6_address::mapped(*v4);
    else
      address = io::parse_ipv6(word);
    if (!address || address->is_link_local())
      return true; // not an address, or one with no interface to send from
    if (count == out.size())
      return false;
    out[count++] = *address;
    return true;
  });
  return count;
}

} // namespace vtr::dns
