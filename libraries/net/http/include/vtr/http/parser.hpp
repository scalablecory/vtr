// HTTP/1.1 message parsing (RFC 9110, RFC 9112), sans-I/O and transport-agnostic.
//
// head_parser finds the end of the request head incrementally (each call scans only new
// bytes, so arbitrary segmentation costs linear time), then parses the complete head once
// into a request_head whose strings borrow from the caller's buffer. chunked_decoder
// decodes a chunked body incrementally, in place. response_parser and response_head do the
// same for a response, on the client side (the "responses" section below). The file also
// holds the shared helpers: is_tchar, iequal, reason_phrase and format_http_date.
//
// Field entries: the parsers keep no table of their own. A head's entries (one `field`
// each) are one run taken from the alloc::arena the caller gives (vtr/arena/arena.hpp,
// decision 0114: the allocation inlines to its bump), in one allocation sized by counting
// the field lines first; the caller owns the arena and decides how long the entries live.
// The strings borrow from the bytes parsed, so a caller that wants the whole head to live
// as long as the arena copies the head into it first (copy_into) and parses the copy, as
// the server and clients do. A head is bounded by one byte budget, limits::max_head, which
// counts its bytes and its entries together (field_entry_bytes each); trailers likewise
// under max_trailer. Over the budget, or with the arena's memory refusing, the message is
// refused (431 for a request, a 502 error for a response): nothing is truncated. The server
// tells a refusal of the memory from a head over its budget by the memory's
// arena_stats::refusals, and answers it 503.
//
// Framing is strict, to leave no room for request smuggling: CR LF line endings only, no
// obs-fold, no whitespace between field name and colon, one Content-Length value (repeats
// must agree), Transfer-Encoding only as exactly "chunked" in HTTP/1.1, and never together
// with Content-Length. HTTP/1.1 requests need exactly one Host.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/arena/arena.hpp>

namespace vtr::http {

// Per-message bounds on what a peer may send.
struct limits {
  // The head's budget in bytes: the request or status line, the field lines with their
  // framing, the empty line, and field_entry_bytes per field. A request over it gets 431
  // (414 when the request line alone is longer); a response over it is refused.
  std::uint32_t max_head = 8192;
  std::uint64_t max_body = 64 * 1024; // decoded body bytes
  std::uint32_t max_chunk_ext = 256;  // bytes of chunk extensions per chunk line
  // The trailer section's budget, counted as max_head is: its bytes plus
  // field_entry_bytes per trailer field.
  std::uint32_t max_trailer = 4096;
};

// A field: name and value borrowed from the message bytes.
struct field {
  std::string_view name, value;
};

// What each field costs against a head's or trailer section's budget beyond its bytes:
// its entry in the arena.
inline constexpr std::size_t field_entry_bytes = sizeof(field);

// Copies `bytes` into `arena`, so that what is parsed from the copy lives as long as the
// arena rather than the buffer the bytes arrived in. Empty when `bytes` is empty or the
// arena's memory refuses.
inline std::span<char> copy_into(alloc::arena& arena, std::span<const char> bytes) noexcept {
  if (bytes.empty())
    return {};
  auto* p = static_cast<char*>(arena.allocate(bytes.size(), 1));
  if (p == nullptr)
    return {};
  std::memcpy(p, bytes.data(), bytes.size());
  return {p, bytes.size()};
}

// Copies `fields` into `arena`, their names and values in one run and their entries in
// another, into `out`: for fields that arrived some other way than a parse of their bytes
// (HTTP/2's decoded lists). False, and `out` empty, when the arena's memory refuses.
bool copy_fields(alloc::arena& arena, std::span<const field> fields,
                 std::span<const field>& out) noexcept;

enum class framing : std::uint8_t { none, length, chunked };

// A parsed request head. Strings borrow from the bytes given to the parser; `fields` and
// `trailer_fields` point into the arena it was given (HTTP/2's adapter fills one the same
// way, in the request's arena).
struct request_head {
  std::string_view method, target;
  // The protocol that carried the request: 1 for HTTP/1.x (version_minor says which), 2
  // for HTTP/2 (http2's server sets it), 3 for HTTP/3. version_minor keeps its default
  // when it is not 1.
  std::uint8_t version_major = 1;
  std::uint8_t version_minor = 1; // the x of HTTP/1.x
  framing body = framing::none;
  std::uint32_t field_count = 0;
  // Trailer fields of a chunked body (parse_trailers), in their own run.
  std::uint32_t trailer_count = 0;
  const field* fields = nullptr;
  const field* trailer_fields = nullptr;
  std::uint64_t content_length = 0;
  std::string_view host;
  bool keep_alive = true;
  bool expect_continue = false;

  // Back to the state of a new head.
  void clear() noexcept { *this = {}; }
  // The version as an access log names it: "HTTP/1.0", "HTTP/1.1", "HTTP/2" or "HTTP/3".
  [[nodiscard]] constexpr std::string_view version_text() const noexcept {
    if (version_major == 2)
      return "HTTP/2";
    if (version_major == 3)
      return "HTTP/3";
    return version_minor == 0 ? "HTTP/1.0" : "HTTP/1.1";
  }

  // First field with this name (case-insensitive), or empty.
  [[nodiscard]] std::string_view find(std::string_view name) const noexcept;
  [[nodiscard]] std::span<const field> all_fields() const noexcept { return {fields, field_count}; }
  [[nodiscard]] std::span<const field> trailers() const noexcept {
    return {trailer_fields, trailer_count};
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

// Finds and parses a request head. One per request (reset() for the next).
class head_parser {
public:
  // `data` is everything received so far for this request (it may grow between calls; it
  // must start at the same place). Returns complete once the head ended; head_size() is
  // then its length in bytes and `out` is filled, its field entries taken from `entries`.
  head_state feed(std::span<const char> data, const limits& lim, request_head& out,
                  alloc::arena& entries) noexcept;
  // feed() in two steps, for a caller that places the entries once it knows where the head
  // ends: locate() as feed() without parsing; once it returned complete, parse() with the
  // same `data` (still holding the head).
  head_state locate(std::span<const char> data, const limits& lim) noexcept;
  head_state parse(std::span<const char> data, const limits& lim, request_head& out,
                   alloc::arena& entries) noexcept;
  [[nodiscard]] std::size_t head_size() const noexcept { return end_; }
  [[nodiscard]] const parse_error& error() const noexcept { return err_; }
  void reset() noexcept { *this = {}; }

private:
  head_state fail(std::uint16_t status, const char* why) noexcept {
    err_ = {status, why};
    return head_state::failed;
  }
  head_state parse_head(std::string_view head, const limits& lim, request_head& out,
                        alloc::arena& entries) noexcept;
  head_state request_line(std::string_view line, request_head& out) noexcept;
  head_state check_target(request_head& out) noexcept;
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

// A parsed response head; strings and entries as in request_head.
struct response_head {
  std::uint8_t version_minor = 1;
  std::uint16_t status = 0;
  std::string_view reason;
  std::uint32_t field_count = 0;
  std::uint32_t trailer_count = 0; // parse_response_trailers
  const field* fields = nullptr;
  const field* trailer_fields = nullptr;
  response_framing body = response_framing::none;
  std::uint64_t content_length = 0;
  bool keep_alive = true; // the connection may carry another request after this response
  void clear() noexcept { *this = {}; }
  [[nodiscard]] bool interim() const noexcept { return status >= 100 && status < 200; }
  [[nodiscard]] std::string_view find(std::string_view name) const noexcept;
  [[nodiscard]] std::span<const field> all_fields() const noexcept { return {fields, field_count}; }
  [[nodiscard]] std::span<const field> trailers() const noexcept {
    return {trailer_fields, trailer_count};
  }
  [[nodiscard]] std::string_view find_trailer(std::string_view name) const noexcept;
};

// Finds and parses a response head. One per response (reset() for the next).
class response_parser {
public:
  // As head_parser::feed. `head_request`: the request was HEAD (no body, whatever the
  // fields say). `lim.max_body` bounds a declared length.
  head_state feed(std::span<const char> data, const limits& lim, bool head_request,
                  response_head& out, alloc::arena& entries) noexcept;
  // The same for a user agent that owns the bytes: each obs-fold in a field value (CR LF
  // followed by SP or HTAB) is replaced in place with SP before the value is interpreted
  // (RFC 9112 5.2, MUST), rather than refused as the overload above does (which a gateway
  // may do instead: it answers 502). A fold right after the status line is still refused
  // (RFC 9112 2.2: whitespace before the first field).
  head_state feed_unfolding(std::span<char> data, const limits& lim, bool head_request,
                            response_head& out, alloc::arena& entries) noexcept;
  // feed_unfolding() in two steps, as head_parser::locate and parse.
  head_state locate(std::span<const char> data, const limits& lim) noexcept;
  head_state parse_unfolding(std::span<char> data, const limits& lim, bool head_request,
                             response_head& out, alloc::arena& entries) noexcept;
  [[nodiscard]] std::size_t head_size() const noexcept { return end_; }
  [[nodiscard]] const parse_error& error() const noexcept { return err_; }
  // Whether the head failed because it, with an entry for each field, is over max_head.
  [[nodiscard]] bool over_limit() const noexcept { return over_; }
  void reset() noexcept { *this = {}; }

private:
  head_state fail(const char* why) noexcept {
    err_ = {502, why};
    return head_state::failed;
  }
  head_state fail_over(const char* why) noexcept {
    over_ = true;
    return fail(why);
  }
  head_state parse(std::string_view head, const limits& lim, bool head_request, response_head& out,
                   alloc::arena& entries) noexcept;
  std::size_t scanned_ = 0;
  std::size_t end_ = 0;
  parse_error err_{};
  bool over_ = false;
};

// A response's trailer section, as parse_trailers (errors carry 502).
bool parse_response_trailers(std::string_view text, const limits& lim, response_head& head,
                             alloc::arena& entries, parse_error& err) noexcept;
// The same for a user agent that owns the buffer: each obs-fold after a field line is
// replaced in place with SP first (RFC 9112 5.2, MUST, as response_parser::feed_unfolding
// does for the head); a fold before the first field is still refused.
bool parse_response_trailers_unfolding(std::span<char> text, const limits& lim, response_head& head,
                                       alloc::arena& entries, parse_error& err) noexcept;

// Parses a trailer section (field lines each ending in CR LF, optionally the final empty line) into
// `head`'s trailer_fields, taken from `entries`, setting trailer_count. The strings borrow from
// `text`. Fails with 431 when the section's bytes and entries exceed max_trailer or the arena's
// memory refuses, and 400 for a malformed line. Trailer fields never change framing or routing; the
// server only exposes them (RFC 9110 6.5).
bool parse_trailers(std::string_view text, const limits& lim, request_head& head,
                    alloc::arena& entries, parse_error& err) noexcept;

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

// For http2 and http3 only (RFC 9113 8.3.1, RFC 9114 4.3.1): whether a Host field and an
// :authority name one entity, compared after RFC 3986 6.2's normalization: the userinfo as
// written but for its percent-encoding (an empty one is not none), the host in any case,
// and the port without leading zeros, empty or `scheme`'s default (6.2.3: 80 for http, 443
// for https) the same as none. Out of line (src/authority.cpp), so the two link one copy.
bool same_authority(std::string_view a, std::string_view b, std::string_view scheme) noexcept;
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
// The standard phrases (RFC 9110 15 and the registered extensions, 507 among them).
// web's src/respond.cpp reason_of mirrors the 4xx and 5xx ones with a newline: change both.
constexpr std::string_view reason_phrase(std::uint16_t status) noexcept {
  switch (status) {
  case 100:
    return "Continue";
  case 101:
    return "Switching Protocols";
  case 102:
    return "Processing";
  case 103:
    return "Early Hints";
  case 200:
    return "OK";
  case 201:
    return "Created";
  case 202:
    return "Accepted";
  case 203:
    return "Non-Authoritative Information";
  case 204:
    return "No Content";
  case 205:
    return "Reset Content";
  case 206:
    return "Partial Content";
  case 207:
    return "Multi-Status";
  case 208:
    return "Already Reported";
  case 226:
    return "IM Used";
  case 300:
    return "Multiple Choices";
  case 301:
    return "Moved Permanently";
  case 302:
    return "Found";
  case 303:
    return "See Other";
  case 304:
    return "Not Modified";
  case 305:
    return "Use Proxy";
  case 307:
    return "Temporary Redirect";
  case 308:
    return "Permanent Redirect";
  case 400:
    return "Bad Request";
  case 401:
    return "Unauthorized";
  case 402:
    return "Payment Required";
  case 403:
    return "Forbidden";
  case 404:
    return "Not Found";
  case 405:
    return "Method Not Allowed";
  case 406:
    return "Not Acceptable";
  case 407:
    return "Proxy Authentication Required";
  case 408:
    return "Request Timeout";
  case 409:
    return "Conflict";
  case 410:
    return "Gone";
  case 411:
    return "Length Required";
  case 412:
    return "Precondition Failed";
  case 413:
    return "Content Too Large";
  case 414:
    return "URI Too Long";
  case 415:
    return "Unsupported Media Type";
  case 416:
    return "Range Not Satisfiable";
  case 417:
    return "Expectation Failed";
  case 421:
    return "Misdirected Request";
  case 422:
    return "Unprocessable Content";
  case 423:
    return "Locked";
  case 424:
    return "Failed Dependency";
  case 425:
    return "Too Early";
  case 426:
    return "Upgrade Required";
  case 428:
    return "Precondition Required";
  case 429:
    return "Too Many Requests";
  case 431:
    return "Request Header Fields Too Large";
  case 451:
    return "Unavailable For Legal Reasons";
  case 500:
    return "Internal Server Error";
  case 501:
    return "Not Implemented";
  case 502:
    return "Bad Gateway";
  case 503:
    return "Service Unavailable";
  case 504:
    return "Gateway Timeout";
  case 505:
    return "HTTP Version Not Supported";
  case 506:
    return "Variant Also Negotiates";
  case 507:
    return "Insufficient Storage";
  case 508:
    return "Loop Detected";
  case 510:
    return "Not Extended";
  case 511:
    return "Network Authentication Required";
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
  // Fixed-width fields of IMF-fixdate (RFC 9110 5.6.7: 2DIGIT day, hour, minute,
  // second): two digits in place, not `charconv`, which writes to a span and returns a
  // length this layout does not need.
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

// A handler that is a Date source (RFC 9110 6.6.1): `unix_time()` gives seconds since 1970
// as std::int64_t, or as a std::optional<std::int64_t> that is empty while the clock is
// not set (no Date then: a server without a reliable clock sends none).
template <class H>
concept dated_handler = requires(const H& h) {
  { h.unix_time() } -> std::convertible_to<std::int64_t>;
} || requires(const H& h) {
  { h.unix_time() } -> std::convertible_to<std::optional<std::int64_t>>;
};

// The Date field's value for `handler`'s current time into `out`: its view, or an empty one
// when it has no time now.
template <dated_handler H>
std::string_view date_field(const H& handler, char (&out)[29]) noexcept {
  const auto t = handler.unix_time();
  if constexpr (std::is_convertible_v<decltype(t), std::int64_t>) {
    format_http_date(t, out);
  } else {
    if (!t)
      return {};
    format_http_date(*t, out);
  }
  return {out, sizeof out};
}

} // namespace vtr::http
