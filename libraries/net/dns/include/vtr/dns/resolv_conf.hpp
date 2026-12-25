// The name servers, the search line and `ndots` of a resolver configuration file's text, in the
// format of resolv.conf(5) (the file itself is the host's: a composition reads it and passes
// the text): each `nameserver ADDRESS` line names one server, asked in the file's order. Other
// options and keywords (sortlist) are not read; a line whose first non-blank character
// is `#` or `;` is a comment. Into IPv4 addresses, an IPv6 server or an address that does
// not parse is skipped; into IPv6 ones (for a dual-stack resolver), every server, an IPv4
// one mapped (::ffff:a.b.c.d), except a link-local one (with its `%zone` it does not parse;
// without one it names no interface) and one that does not parse. Past `out`'s size the
// rest are dropped. The text is untrusted (any file a user can write): the parser reads it
// once, bounded by its size, and never throws.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>

namespace vtr::dns {

namespace detail {
// The line's next word, taken off its front: up to a blank or a comment; empty at the end.
constexpr std::string_view take_setting(std::string_view& line) noexcept {
  constexpr auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
  while (!line.empty() && blank(line.front()))
    line.remove_prefix(1);
  std::size_t size = 0;
  while (size < line.size() && !blank(line[size]) && line[size] != '#' && line[size] != ';')
    ++size;
  const std::string_view word = line.substr(0, size);
  line.remove_prefix(size);
  return word;
}

// Calls `take(keyword, rest)` with each line's first word, when blanks follow it, and what is
// behind it, in order, until it returns false.
template <class Take>
constexpr void for_each_setting(std::string_view text, Take take) noexcept {
  while (!text.empty()) {
    const std::size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    const std::string_view keyword = take_setting(line);
    if (keyword.empty() || line.empty() || line.front() == '#' || line.front() == ';')
      continue; // a comment, or a keyword alone
    if (!take(keyword, line))
      return;
  }
}

// Calls `take(word)` with each nameserver line's address word, in order, until it returns
// false.
template <class Take>
constexpr void for_each_nameserver(std::string_view text, Take take) noexcept {
  for_each_setting(text, [&](std::string_view keyword, std::string_view rest) {
    return keyword != "nameserver" || take(take_setting(rest));
  });
}
} // namespace detail

// Fills `out` with the suffixes of the last `search` or `domain` line in `text`, in order, as
// views into it: how many. An earlier such line does not count (resolv.conf(5)). Each is
// without the dot that may end it; the root domain, ".", which adds nothing to a name, is left
// out. What is no domain's name is given as it stands: search_list leaves it out.
constexpr std::size_t parse_search_line(std::string_view text,
                                        std::span<std::string_view> out) noexcept {
  std::size_t count = 0;
  detail::for_each_setting(text, [&](std::string_view keyword, std::string_view rest) {
    if (keyword != "search" && keyword != "domain")
      return true;
    auto word = detail::take_setting(rest);
    if (word.empty())
      return true; // it says nothing, and an earlier one stays
    for (count = 0; !word.empty(); word = detail::take_setting(rest)) {
      if (word.ends_with('.'))
        word.remove_suffix(1);
      if (!word.empty() && count < out.size())
        out[count++] = word;
    }
    return true;
  });
  return count;
}

// The N of the last `options ndots:N` in `text`, at most 15: how many dots make a name whole.
// Without one, or with one that is no number, it is 1 (resolv.conf(5)).
constexpr std::uint8_t parse_ndots(std::string_view text) noexcept {
  constexpr std::string_view option = "ndots:";
  unsigned dots = 1;
  detail::for_each_setting(text, [&](std::string_view keyword, std::string_view rest) {
    if (keyword != "options")
      return true;
    for (auto word = detail::take_setting(rest); !word.empty(); word = detail::take_setting(rest)) {
      if (!word.starts_with(option))
        continue;
      word.remove_prefix(option.size());
      if (word.empty() || word.find_first_not_of("0123456789") != std::string_view::npos)
        continue;
      dots = 0;
      for (const char digit : word)
        dots = std::min(dots * 10 + static_cast<unsigned>(digit - '0'), 15u);
    }
    return true;
  });
  return static_cast<std::uint8_t>(dots);
}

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
