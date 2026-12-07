// HTTP/1.1 request parsing (RFC 9110, RFC 9112), sans-I/O and transport-agnostic.
//
// head_parser finds the end of the request head incrementally (each call scans only new
// bytes, so arbitrary segmentation costs linear time), then parses the complete head once
// into a request_head whose strings borrow from the caller's buffer. chunked_decoder
// decodes a chunked body incrementally, in place.
//
// Framing is strict, to leave no room for request smuggling: CR LF line endings only, no
// obs-fold, no whitespace between field name and colon, one Content-Length value (repeats
// must agree), Transfer-Encoding only as exactly "chunked" in HTTP/1.1, and never together
// with Content-Length. HTTP/1.1 requests need exactly one Host.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace vtr::http {

struct limits {
  std::uint32_t max_head = 8192; // request line + fields + terminating empty line
  std::uint16_t max_fields = 64;
  std::uint64_t max_body = 64 * 1024; // decoded body bytes
  std::uint32_t max_chunk_ext = 256;  // bytes of chunk extensions per chunk line
  std::uint32_t max_trailer = 4096;   // bytes of trailer section
};

inline constexpr std::uint16_t max_fields_storage = 64;

struct field {
  std::string_view name, value;
};

enum class framing : std::uint8_t { none, length, chunked };

struct request_head {
  std::string_view method, target;
  std::uint8_t version_minor = 1; // HTTP/1.x
  field fields[max_fields_storage];
  std::uint16_t field_count = 0;
  framing body = framing::none;
  std::uint64_t content_length = 0;
  std::string_view host;
  bool keep_alive = true;
  bool expect_continue = false;

  // First field with this name (case-insensitive), or empty.
  [[nodiscard]] std::string_view find(std::string_view name) const noexcept;
  [[nodiscard]] std::span<const field> all_fields() const noexcept { return {fields, field_count}; }
};

// Outcome of parsing: `status` is the HTTP status to answer with when `ok` is false.
struct parse_error {
  std::uint16_t status = 400;
  const char* reason = "";
};

enum class head_state : std::uint8_t { incomplete, complete, failed };

class head_parser {
public:
  // `data` is everything received so far for this request (it may grow between calls; it
  // must start at the same place). Returns complete once the head ended; head_size() is
  // then its length in bytes and `out` is filled.
  head_state feed(std::span<const char> data, const limits& lim, request_head& out) noexcept;
  [[nodiscard]] std::size_t head_size() const noexcept { return end_; }
  [[nodiscard]] const parse_error& error() const noexcept { return err_; }
  void reset() noexcept { *this = {}; }

private:
  head_state fail(std::uint16_t status, const char* why) noexcept {
    err_ = {status, why};
    return head_state::failed;
  }
  head_state parse(std::string_view head, const limits& lim, request_head& out) noexcept;
  std::size_t scanned_ = 0; // bytes already searched for the terminator
  std::size_t start_ = 0;   // leading empty lines skipped
  std::size_t end_ = 0;
  parse_error err_{};
};

// Decodes chunked transfer coding in place: feed() consumes input bytes and moves decoded
// data to the front of `buf`.
class chunked_decoder {
public:
  struct result {
    std::size_t consumed = 0; // input bytes used
    std::size_t produced = 0; // decoded bytes now at the start of the input region
    bool done = false;        // last chunk and trailers consumed
    bool failed = false;
  };
  result feed(std::span<char> buf, const limits& lim) noexcept;
  [[nodiscard]] std::uint64_t total() const noexcept { return total_; }
  [[nodiscard]] const parse_error& error() const noexcept { return err_; }

private:
  enum class st : std::uint8_t {
    size,
    ext,
    size_lf,
    data,
    data_cr,
    data_lf,
    trailer_line,
    trailer_lf,
    done
  };
  st state_ = st::size;
  std::uint64_t remaining_ = 0;
  std::uint64_t total_ = 0;
  std::uint32_t digits_ = 0, ext_ = 0, trailer_ = 0, line_ = 0;
  parse_error err_{};
};

// RFC 9110 token character.
constexpr bool is_tchar(char c) noexcept {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
    return true;
  switch (c) {
  case '!':
  case '#':
  case '$':
  case '%':
  case '&':
  case '\'':
  case '*':
  case '+':
  case '-':
  case '.':
  case '^':
  case '_':
  case '`':
  case '|':
  case '~':
    return true;
  default:
    return false;
  }
}

constexpr bool iequal(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z')
      x = static_cast<char>(x + 32);
    if (y >= 'A' && y <= 'Z')
      y = static_cast<char>(y + 32);
    if (x != y)
      return false;
  }
  return true;
}

std::string_view reason_phrase(std::uint16_t status) noexcept;

} // namespace vtr::http
