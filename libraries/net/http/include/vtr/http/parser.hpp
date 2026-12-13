// HTTP/1.1 message parsing (RFC 9110, RFC 9112), sans-I/O and transport-agnostic.
//
// head_parser finds the end of the request head incrementally (each call scans only new
// bytes, so arbitrary segmentation costs linear time), then parses the complete head once
// into a request_head whose strings borrow from the caller's buffer. chunked_decoder
// decodes a chunked body incrementally, in place. response_parser and response_head do the
// same for a response, on the client side (the "responses" section below). The file also
// holds the shared helpers: is_tchar, iequal, reason_phrase and format_http_date.
//
// Framing is strict, to leave no room for request smuggling: CR LF line endings only, no
// obs-fold, no whitespace between field name and colon, one Content-Length value (repeats
// must agree), Transfer-Encoding only as exactly "chunked" in HTTP/1.1, and never together
// with Content-Length. HTTP/1.1 requests need exactly one Host.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace vtr::http {

// The fields a request_head or response_head holds, trailers included.
inline constexpr std::uint16_t max_fields_storage = 64;

namespace detail {
// Never defined: field_limit calls it for a count over max_fields_storage, which makes the
// constant expression fail, with this name in the diagnostic.
void max_fields_over_max_fields_storage() noexcept;
} // namespace detail

// limits::max_fields: a constant from 0 to max_fields_storage. A larger one does not
// compile, so a configuration never asks for more fields than a head can hold.
struct field_limit {
  consteval field_limit(unsigned n) noexcept : value(static_cast<std::uint16_t>(n)) {
    if (n > max_fields_storage)
      detail::max_fields_over_max_fields_storage();
  }
  constexpr operator std::uint16_t() const noexcept { return value; }
  std::uint16_t value;
};

struct limits {
  std::uint32_t max_head = 8192;               // request line + fields + terminating empty line
  field_limit max_fields = max_fields_storage; // fields and trailers of one message
  std::uint64_t max_body = 64 * 1024;          // decoded body bytes
  std::uint32_t max_chunk_ext = 256;           // bytes of chunk extensions per chunk line
  std::uint32_t max_trailer = 4096;            // bytes of trailer section
};

struct field {
  std::string_view name, value;
};

enum class framing : std::uint8_t { none, length, chunked };

struct request_head {
  // The field storage is left uninitialized (it is 2 KiB, and zeroing it dominated the
  // cost of parsing a small head); only the first field_count + trailer_count entries are
  // ever read.
  request_head() noexcept {}
  std::string_view method, target;
  std::uint8_t version_minor = 1; // HTTP/1.x
  union {
    field fields[max_fields_storage];
  };
  std::uint16_t field_count = 0;
  framing body = framing::none;
  std::uint64_t content_length = 0;
  std::string_view host;
  bool keep_alive = true;
  bool expect_continue = false;
  // Trailer fields of a chunked body, stored after the head's fields (parse_trailers).
  std::uint16_t trailer_count = 0;

  // Back to the state of a new head (the field storage is not touched).
  void clear() noexcept {
    method = target = host = {};
    version_minor = 1;
    field_count = trailer_count = 0;
    body = framing::none;
    content_length = 0;
    keep_alive = true;
    expect_continue = false;
  }

  // First field with this name (case-insensitive), or empty.
  [[nodiscard]] std::string_view find(std::string_view name) const noexcept;
  [[nodiscard]] std::span<const field> all_fields() const noexcept { return {fields, field_count}; }
  [[nodiscard]] std::span<const field> trailers() const noexcept {
    return {fields + field_count, trailer_count};
  }
  // First trailer field with this name (case-insensitive), or empty.
  [[nodiscard]] std::string_view find_trailer(std::string_view name) const noexcept;
};

// Why parsing failed (head_state::failed, chunked_decoder::result::failed, or a false
// return): `status` is the HTTP status to answer with and `reason` a static description.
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
  head_state too_large(std::string_view head, const limits& lim) noexcept;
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
    // Bytes of the trailer section consumed in this call, at buf[trailer_from..]: field
    // lines with their CR LF, up to and including the final empty line. They follow every
    // produced byte and are left in place, for parse_trailers().
    std::size_t trailer_from = 0, trailer_size = 0;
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

// --- responses (the client side) --------------------------------------------------------
//
// response_parser parses a response head as head_parser does a request head, with the
// same strictness (CR LF only, no obs-fold unless the caller lets it rewrite the bytes, one
// agreeing Content-Length, Transfer-Encoding
// only as exactly "chunked" and never with Content-Length: a response that could be read
// two ways is refused). Its framing follows RFC 9112 6.3: none after HEAD and for 1xx, 204
// and 304; chunked; a length; otherwise until the connection closes. Errors carry 502.

enum class response_framing : std::uint8_t { none, length, chunked, until_close };

struct response_head {
  response_head() noexcept {} // field storage left uninitialized, as in request_head
  std::uint8_t version_minor = 1;
  std::uint16_t status = 0;
  std::string_view reason;
  union {
    field fields[max_fields_storage];
  };
  std::uint16_t field_count = 0;
  std::uint16_t trailer_count = 0; // after the fields (parse_response_trailers)
  response_framing body = response_framing::none;
  std::uint64_t content_length = 0;
  bool keep_alive = true; // the connection may carry another request after this response
  void clear() noexcept {
    version_minor = 1;
    status = 0;
    reason = {};
    field_count = trailer_count = 0;
    body = response_framing::none;
    content_length = 0;
    keep_alive = true;
  }
  [[nodiscard]] bool interim() const noexcept { return status >= 100 && status < 200; }
  [[nodiscard]] std::string_view find(std::string_view name) const noexcept;
  [[nodiscard]] std::span<const field> all_fields() const noexcept { return {fields, field_count}; }
  [[nodiscard]] std::span<const field> trailers() const noexcept {
    return {fields + field_count, trailer_count};
  }
  [[nodiscard]] std::string_view find_trailer(std::string_view name) const noexcept;
};

class response_parser {
public:
  // As head_parser::feed. `head_request`: the request was HEAD (no body, whatever the
  // fields say). `lim.max_body` bounds a declared length.
  head_state feed(std::span<const char> data, const limits& lim, bool head_request,
                  response_head& out) noexcept;
  // The same for a user agent that owns the bytes: each obs-fold in a field value (CR LF
  // followed by SP or HTAB) is replaced in place with SP before the value is interpreted
  // (RFC 9112 5.2, MUST), rather than refused as the overload above does (which a gateway
  // may do instead: it answers 502). A fold right after the status line is still refused
  // (RFC 9112 2.2: whitespace before the first field).
  head_state feed_unfolding(std::span<char> data, const limits& lim, bool head_request,
                            response_head& out) noexcept;
  [[nodiscard]] std::size_t head_size() const noexcept { return end_; }
  [[nodiscard]] const parse_error& error() const noexcept { return err_; }
  void reset() noexcept { *this = {}; }

private:
  head_state fail(const char* why) noexcept {
    err_ = {502, why};
    return head_state::failed;
  }
  // Finds the end of the head (complete, end_ set), or reports incomplete or too large.
  head_state locate(std::span<const char> data, const limits& lim) noexcept;
  head_state parse(std::string_view head, const limits& lim, bool head_request,
                   response_head& out) noexcept;
  std::size_t scanned_ = 0;
  std::size_t end_ = 0;
  parse_error err_{};
};

// A response's trailer section, as parse_trailers.
bool parse_response_trailers(std::string_view text, const limits& lim, response_head& head,
                             parse_error& err) noexcept;
// The same for a user agent that owns the buffer: each obs-fold after a field line is
// replaced in place with SP first (RFC 9112 5.2, MUST, as response_parser::feed_unfolding
// does for the head); a fold before the first field is still refused.
bool parse_response_trailers_unfolding(std::span<char> text, const limits& lim, response_head& head,
                                       parse_error& err) noexcept;

// Parses a trailer section (field lines each ending in CR LF, optionally the final empty
// line) into `head`'s field storage after its header fields, setting trailer_count. The
// strings borrow from `text`. Fails with 431 when the fields do not fit (max_fields counts
// header and trailer fields together) and 400 for a malformed line. Trailer fields never
// change framing or routing; the server only exposes them (RFC 9110 6.5).
bool parse_trailers(std::string_view text, const limits& lim, request_head& head,
                    parse_error& err) noexcept;

namespace detail {
// RFC 9110 token character, the definition.
constexpr bool is_tchar_slow(char c) noexcept {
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
struct tchar_table {
  bool t[256];
  constexpr tchar_table() noexcept : t{} {
    for (int c = 0; c < 256; ++c)
      t[c] = is_tchar_slow(static_cast<char>(c));
  }
};
inline constexpr tchar_table tchars{};
} // namespace detail

// RFC 9110 token character.
constexpr bool is_tchar(char c) noexcept { return detail::tchars.t[static_cast<unsigned char>(c)]; }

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

// constexpr: prepared responses (prepared.hpp) build their status line at compile time.
constexpr std::string_view reason_phrase(std::uint16_t status) noexcept {
  switch (status) {
  case 100:
    return "Continue";
  case 200:
    return "OK";
  case 201:
    return "Created";
  case 204:
    return "No Content";
  case 205:
    return "Reset Content";
  case 301:
    return "Moved Permanently";
  case 304:
    return "Not Modified";
  case 400:
    return "Bad Request";
  case 404:
    return "Not Found";
  case 405:
    return "Method Not Allowed";
  case 408:
    return "Request Timeout";
  case 411:
    return "Length Required";
  case 413:
    return "Content Too Large";
  case 414:
    return "URI Too Long";
  case 417:
    return "Expectation Failed";
  case 431:
    return "Request Header Fields Too Large";
  case 500:
    return "Internal Server Error";
  case 501:
    return "Not Implemented";
  case 503:
    return "Service Unavailable";
  case 505:
    return "HTTP Version Not Supported";
  default:
    return "Status";
  }
}

// IMF-fixdate (RFC 9110 5.6.7), e.g. "Sun, 06 Nov 1994 08:49:37 GMT": 29 characters.
// Inline, so compositions without a wall clock carry none of it.
inline void format_http_date(std::int64_t t, char (&out)[29]) noexcept {
  // Days since 1970-01-01 to a civil date (H. Hinnant's algorithm), proleptic Gregorian.
  std::int64_t days = t / 86400, secs = t % 86400;
  if (secs < 0) {
    secs += 86400;
    --days;
  }
  static constexpr char wdays[] = "ThuFriSatSunMonTueWed"; // 1970-01-01 was a Thursday
  static constexpr char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const auto wd = static_cast<int>(((days % 7) + 7) % 7);
  const std::int64_t z = days + 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp < 10 ? mp + 3 : mp - 9;
  const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400 + (m <= 2 ? 1 : 0);
  auto two = [](char* p, unsigned v) {
    p[0] = static_cast<char>('0' + v / 10);
    p[1] = static_cast<char>('0' + v % 10);
  };
  std::memcpy(out, wdays + wd * 3, 3);
  out[3] = ',';
  out[4] = ' ';
  two(out + 5, d);
  out[7] = ' ';
  std::memcpy(out + 8, months + (m - 1) * 3, 3);
  out[11] = ' ';
  const auto yy = static_cast<unsigned>(y < 0 ? 0 : (y > 9999 ? 9999 : y));
  two(out + 12, yy / 100);
  two(out + 14, yy % 100);
  out[16] = ' ';
  const auto s = static_cast<unsigned>(secs);
  two(out + 17, s / 3600);
  out[19] = ':';
  two(out + 20, s / 60 % 60);
  out[22] = ':';
  two(out + 23, s % 60);
  std::memcpy(out + 25, " GMT", 4);
}

} // namespace vtr::http
