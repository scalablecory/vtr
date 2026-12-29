// QPACK's static table (RFC 9204 Appendix A), indexed from 0, and the lookup an encoder
// uses. Generated from RFC 9204's XML source (table 4, decision 0125's evidence), not
// typed; constexpr, so a prepared section can be built at compile time.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/name_index.hpp>

namespace vtr::qpack {

// A name and a value: a static or dynamic table entry, or a decoded field line.
struct field_line {
  std::string_view name, value;
};

// RFC 9204 Appendix A; index i is static_table[i].
inline constexpr std::size_t static_count = 99;
inline constexpr field_line static_table[static_count] = {
    {":authority", ""},
    {":path", "/"},
    {"age", "0"},
    {"content-disposition", ""},
    {"content-length", "0"},
    {"cookie", ""},
    {"date", ""},
    {"etag", ""},
    {"if-modified-since", ""},
    {"if-none-match", ""},
    {"last-modified", ""},
    {"link", ""},
    {"location", ""},
    {"referer", ""},
    {"set-cookie", ""},
    {":method", "CONNECT"},
    {":method", "DELETE"},
    {":method", "GET"},
    {":method", "HEAD"},
    {":method", "OPTIONS"},
    {":method", "POST"},
    {":method", "PUT"},
    {":scheme", "http"},
    {":scheme", "https"},
    {":status", "103"},
    {":status", "200"},
    {":status", "304"},
    {":status", "404"},
    {":status", "503"},
    {"accept", "*/*"},
    {"accept", "application/dns-message"},
    {"accept-encoding", "gzip, deflate, br"},
    {"accept-ranges", "bytes"},
    {"access-control-allow-headers", "cache-control"},
    {"access-control-allow-headers", "content-type"},
    {"access-control-allow-origin", "*"},
    {"cache-control", "max-age=0"},
    {"cache-control", "max-age=2592000"},
    {"cache-control", "max-age=604800"},
    {"cache-control", "no-cache"},
    {"cache-control", "no-store"},
    {"cache-control", "public, max-age=31536000"},
    {"content-encoding", "br"},
    {"content-encoding", "gzip"},
    {"content-type", "application/dns-message"},
    {"content-type", "application/javascript"},
    {"content-type", "application/json"},
    {"content-type", "application/x-www-form-urlencoded"},
    {"content-type", "image/gif"},
    {"content-type", "image/jpeg"},
    {"content-type", "image/png"},
    {"content-type", "text/css"},
    {"content-type", "text/html; charset=utf-8"},
    {"content-type", "text/plain"},
    {"content-type", "text/plain;charset=utf-8"},
    {"range", "bytes=0-"},
    {"strict-transport-security", "max-age=31536000"},
    {"strict-transport-security", "max-age=31536000; includesubdomains"},
    {"strict-transport-security", "max-age=31536000; includesubdomains; preload"},
    {"vary", "accept-encoding"},
    {"vary", "origin"},
    {"x-content-type-options", "nosniff"},
    {"x-xss-protection", "1; mode=block"},
    {":status", "100"},
    {":status", "204"},
    {":status", "206"},
    {":status", "302"},
    {":status", "400"},
    {":status", "403"},
    {":status", "421"},
    {":status", "425"},
    {":status", "500"},
    {"accept-language", ""},
    {"access-control-allow-credentials", "FALSE"},
    {"access-control-allow-credentials", "TRUE"},
    {"access-control-allow-headers", "*"},
    {"access-control-allow-methods", "get"},
    {"access-control-allow-methods", "get, post, options"},
    {"access-control-allow-methods", "options"},
    {"access-control-expose-headers", "content-length"},
    {"access-control-request-headers", "content-type"},
    {"access-control-request-method", "get"},
    {"access-control-request-method", "post"},
    {"alt-svc", "clear"},
    {"authorization", ""},
    {"content-security-policy", "script-src 'none'; object-src 'none'; base-uri 'none'"},
    {"early-data", "1"},
    {"expect-ct", ""},
    {"forwarded", ""},
    {"if-range", ""},
    {"origin", ""},
    {"purpose", "prefetch"},
    {"server", ""},
    {"timing-allow-origin", "*"},
    {"upgrade-insecure-requests", "1"},
    {"user-agent", ""},
    {"x-forwarded-for", ""},
    {"x-frame-options", "deny"},
    {"x-frame-options", "sameorigin"},
};

inline constexpr auto static_names =
    field_coding::index_names<field_coding::longest_name(static_table)>(static_table);

// What a table holds of one field: an entry with its name and value, and one with its
// name. `none` where there is no such entry.
struct table_match {
  static constexpr std::uint64_t none = ~std::uint64_t{0};
  std::uint64_t full = none; // index of an entry with this name and value
  std::uint64_t name = none; // index of an entry with this name
};

// The static entries for `name` (compared case-insensitively: the table's names are
// lowercase, as HTTP/3 sends names) and `value`.
constexpr table_match find_static(std::string_view name, std::string_view value) noexcept {
  table_match m;
  for (const std::uint8_t i : static_names.of(name.size()))
    if (field_coding::equal_lower(static_table[i].name, name)) {
      if (m.name == table_match::none)
        m.name = i;
      if (static_table[i].value == value) {
        m.full = i;
        return m;
      }
    }
  return m;
}

} // namespace vtr::qpack
