// The field rules both request parsers apply (src/parser.cpp's head_parser and
// src/request_parser.cpp's request_builder): optional whitespace, list elements, decimal
// lengths and the Host field's characters. For those two sources only, no header includes
// it: each gets its own copy, with internal linkage, so an image that links only one parser
// carries only its copy.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/charconv/integer.hpp>

namespace vtr::http {
namespace {

std::string_view trim_ows(std::string_view v) noexcept {
  while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
    v.remove_prefix(1);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
    v.remove_suffix(1);
  return v;
}

// Calls fn(token) for each comma-separated list element (empty elements skipped).
template <class F>
void each_list_item(std::string_view v, F&& fn) noexcept {
  while (!v.empty()) {
    const auto comma = v.find(',');
    fn(trim_ows(v.substr(0, comma)));
    if (comma == std::string_view::npos)
      break;
    v.remove_prefix(comma + 1);
  }
}

// At most 19 digits, leading zeros included: every such text fits 64 bits, and a longer
// one is refused rather than read.
bool parse_decimal(std::string_view v, std::uint64_t& out) noexcept {
  if (v.size() > 19)
    return false;
  const auto value = charconv::to_integer<std::uint64_t>(v);
  if (value.has_value())
    out = *value;
  return value.has_value();
}

// RFC 9110 7.2: Host = uri-host [ ":" port ], uri-host a reg-name, IPv4 or IP literal.
// A table, as for tchar: the search through the punctuation per character was a tenth of
// the parse time (callgrind).
struct host_table {
  bool allowed[256];
  constexpr host_table() noexcept : allowed{} {
    for (int c = 0; c < 256; ++c)
      allowed[c] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    for (char c : std::string_view("-._~%!$&'()*+,;=:[]"))
      allowed[static_cast<unsigned char>(c)] = true;
  }
};
constexpr host_table host_chars{};
bool valid_host(std::string_view h) noexcept {
  for (char c : h)
    if (!host_chars.allowed[static_cast<unsigned char>(c)])
      return false;
  return true;
}

} // namespace
} // namespace vtr::http
