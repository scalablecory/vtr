// A request head and chunk framing as both clients write them (http::client and
// http::pipelined_client, decision 0051), so their wire output is the same.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>

namespace vtr::http::detail {

enum class request_body : std::uint8_t { none, length, chunked };

struct request_head_parts {
  std::string_view method, target, host;
  prepared_view prepared{};
  std::span<const field> fields;
  request_body body = request_body::none;
  std::uint64_t length = 0;     // the Content-Length, when body is length
  bool expect_continue = false; // adds "Expect: 100-continue"
};

// The largest framing field a head can get: "Content-Length: " 20 digits CR LF.
inline constexpr std::size_t max_framing_field = 38;

// Calls put(string_view) for each piece of the head, in order.
template <class Put>
void format_request_head(const request_head_parts& p, Put&& put) noexcept {
  put(p.method);
  put(" ");
  put(p.target);
  put(" HTTP/1.1\r\n");
  if (!p.prepared.has(has_host)) {
    put("Host: ");
    put(p.host);
    put("\r\n");
  }
  put(p.prepared.image);
  for (const field& f : p.fields) {
    put(f.name);
    put(": ");
    put(f.value);
    put("\r\n");
  }
  if (p.expect_continue)
    put("Expect: 100-continue\r\n");
  if (p.body == request_body::length) {
    char d[20];
    int k = 20;
    std::uint64_t v = p.length;
    do
      d[--k] = static_cast<char>('0' + v % 10);
    while (v /= 10);
    put("Content-Length: ");
    put(std::string_view(d + k, static_cast<std::size_t>(20 - k)));
    put("\r\n");
  } else if (p.body == request_body::chunked) {
    put("Transfer-Encoding: chunked\r\n");
  }
  put("\r\n");
}

[[nodiscard]] inline std::size_t request_head_size(const request_head_parts& p) noexcept {
  std::size_t n = 0;
  format_request_head(p, [&](std::string_view s) { n += s.size(); });
  return n;
}

// Writes the head into `out` (which has request_head_size(p) bytes).
inline void write_request_head(const request_head_parts& p, std::byte* out) noexcept {
  std::size_t at = 0;
  format_request_head(p, [&](std::string_view s) {
    for (char c : s)
      out[at++] = static_cast<std::byte>(c);
  });
}

// The largest chunk-size line: 16 hex digits and CR LF.
inline constexpr std::uint32_t max_chunk_line = 18;

// Writes the chunk-size line for `size` into `out`; returns its length.
inline std::size_t chunk_size_line(std::uint64_t size, std::byte (&out)[max_chunk_line]) noexcept {
  char hex[16];
  int n = 0;
  for (std::uint64_t v = size; v || n == 0; v >>= 4)
    hex[n++] = "0123456789abcdef"[v & 15];
  for (int i = 0; i < n; ++i)
    out[i] = std::byte(hex[n - 1 - i]);
  out[n] = std::byte{'\r'};
  out[n + 1] = std::byte{'\n'};
  return static_cast<std::size_t>(n) + 2;
}

inline constexpr std::byte crlf_bytes[2] = {std::byte{'\r'}, std::byte{'\n'}};
inline constexpr std::byte last_chunk_bytes[5] = {std::byte{'0'}, std::byte{'\r'}, std::byte{'\n'},
                                                  std::byte{'\r'}, std::byte{'\n'}};

} // namespace vtr::http::detail
