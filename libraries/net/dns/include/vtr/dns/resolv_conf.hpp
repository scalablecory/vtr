// The name servers of a resolver configuration file's text, in the format of resolv.conf(5)
// (the file itself is the host's: a composition reads it and passes the text): each
// `nameserver ADDRESS` line names one server, asked in the file's order. Other keywords
// (search, domain, options, sortlist) are not read; a line whose first non-blank character
// is `#` or `;` is a comment. An IPv6 server, or an address that does not parse, is
// skipped; past `out`'s size the rest are dropped. The text is untrusted (any file a
// user can write): the parser reads it once, bounded by its size, and never throws.
#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>

namespace vtr::dns {

// Fills `out` with the IPv4 name servers in `text`, in order: how many.
constexpr std::size_t parse_resolv_conf(std::string_view text,
                                        std::span<io::ipv4_address> out) noexcept {
  constexpr auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
  std::size_t count = 0;
  while (!text.empty()) {
    const std::size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    while (!line.empty() && blank(line.front()))
      line.remove_prefix(1);
    constexpr std::string_view keyword = "nameserver";
    if (!line.starts_with(keyword) || line.size() == keyword.size() ||
        !blank(line[keyword.size()]))
      continue; // a comment, another keyword, or not this one
    line.remove_prefix(keyword.size());
    while (!line.empty() && blank(line.front()))
      line.remove_prefix(1);
    std::size_t word = 0;
    while (word < line.size() && !blank(line[word]) && line[word] != '#' && line[word] != ';')
      ++word;
    const auto address = io::parse_ipv4(line.substr(0, word));
    if (!address)
      continue; // IPv6, or not an address
    if (count == out.size())
      break;
    out[count++] = *address;
  }
  return count;
}

} // namespace vtr::dns
