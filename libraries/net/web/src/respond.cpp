// The router's responses that are not a handler's: statuses with their reason phrase, text
// bodies, a 201's Location, and the Allow field of a 405 (detail/respond.hpp).
#include <cstring>
#include <vtr/web/detail/heads.hpp>
#include <vtr/web/detail/respond.hpp>

namespace vtr::web::detail {

// Mirrored in libraries/net/http/include/vtr/http/parser.hpp reason_phrase, with a newline:
// change both.
std::string_view reason_of(std::uint16_t code) noexcept {
  switch (code) {
  case 400:
    return "Bad Request\n";
  case 401:
    return "Unauthorized\n";
  case 402:
    return "Payment Required\n";
  case 403:
    return "Forbidden\n";
  case 404:
    return "Not Found\n";
  case 405:
    return "Method Not Allowed\n";
  case 406:
    return "Not Acceptable\n";
  case 407:
    return "Proxy Authentication Required\n";
  case 408:
    return "Request Timeout\n";
  case 409:
    return "Conflict\n";
  case 410:
    return "Gone\n";
  case 411:
    return "Length Required\n";
  case 412:
    return "Precondition Failed\n";
  case 413:
    return "Content Too Large\n";
  case 414:
    return "URI Too Long\n";
  case 415:
    return "Unsupported Media Type\n";
  case 416:
    return "Range Not Satisfiable\n";
  case 417:
    return "Expectation Failed\n";
  case 421:
    return "Misdirected Request\n";
  case 422:
    return "Unprocessable Content\n";
  case 423:
    return "Locked\n";
  case 424:
    return "Failed Dependency\n";
  case 425:
    return "Too Early\n";
  case 426:
    return "Upgrade Required\n";
  case 428:
    return "Precondition Required\n";
  case 429:
    return "Too Many Requests\n";
  case 431:
    return "Request Header Fields Too Large\n";
  case 451:
    return "Unavailable For Legal Reasons\n";
  case 500:
    return "Internal Server Error\n";
  case 501:
    return "Not Implemented\n";
  case 502:
    return "Bad Gateway\n";
  case 503:
    return "Service Unavailable\n";
  case 504:
    return "Gateway Timeout\n";
  case 505:
    return "HTTP Version Not Supported\n";
  case 506:
    return "Variant Also Negotiates\n";
  case 507:
    return "Insufficient Storage\n";
  case 508:
    return "Loop Detected\n";
  case 510:
    return "Not Extended\n";
  case 511:
    return "Network Authentication Required\n";
  default:
    return code >= 500 ? "Server Error\n" : "Client Error\n";
  }
}

void write_status(http::response& rs, std::uint16_t code) noexcept {
  rs.status = code;
  if (code >= 400)
    (void)rs.write(reason_of(code)); // a reason that does not fit leaves the body empty
}

void write_unauthorized(http::response& rs, std::string_view challenge) noexcept {
  write_status(rs, 401);
  if (!rs.add_field("WWW-Authenticate", challenge)) {
    rs.clear_body();
    rs.content_type = http::default_content_type();
    write_status(rs, 500);
  }
}

void write_word(http::response& rs, std::uint16_t code, std::string_view word) noexcept {
  if (rs.status != code || word.empty())
    return;
  rs.clear_body();
  if (rs.write(word))
    (void)rs.write("\n");
}

void write_unavailable(http::response& rs, std::uint32_t retry_after_s) noexcept {
  // 2^0 to 2^17 s: constant text, so the field's value outlives the response head.
  static constexpr std::string_view powers[] = {
      "1",   "2",    "4",    "8",    "16",   "32",    "64",    "128",   "256",
      "512", "1024", "2048", "4096", "8192", "16384", "32768", "65536", "131072"};
  std::size_t at = 0;
  while (at + 1 < std::size(powers) && (std::uint32_t{1} << at) < retry_after_s)
    ++at;
  write_status(rs, 503);
  (void)rs.add_field("Retry-After", powers[at]); // a response with no room keeps the 503
}

void write_text(http::response& rs, std::string_view text) noexcept {
  if (!rs.write(text))
    rs.status = 500; // nothing was appended: the body is empty
}

namespace {

constexpr bool is_hex(char c) noexcept {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Whether `text` holds only the bytes a URI-reference may (RFC 3986 2.2, 2.3: unreserved,
// gen-delims and sub-delims), each '%' starting an escape of two hex digits (2.1). Not the
// grammar's structure (uri::parse's, whose code a program that sends no Location would
// then hold): what this refuses is what could not be a URI in any position.
bool uri_bytes(std::string_view text) noexcept {
  static constexpr std::string_view others = "-._~:/?#[]@!$&'()*+,;=";
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
      continue;
    if (c == '%') {
      if (i + 2 >= text.size() || !is_hex(text[i + 1]) || !is_hex(text[i + 2]))
        return false;
      i += 2;
      continue;
    }
    if (others.find(c) == std::string_view::npos)
      return false;
  }
  return true;
}

} // namespace

void write_location(http::response& rs, std::string_view location) noexcept {
  if (uri_bytes(location) && rs.add_field("Location", location)) {
    rs.status = 201;
    return;
  }
  rs.clear_body();
  rs.content_type = http::default_content_type(); // a body type may have set its own
  write_status(rs, 500);
}

bool write_allow(http::response& rs, std::uint32_t bits, std::span<const std::string_view> methods,
                 alloc::arena& arena) noexcept {
  std::size_t size = 0;
  for (std::size_t i = 0; i < methods.size(); ++i)
    if (bits & (std::uint32_t{1} << i))
      size += methods[i].size() + 2;
  if (size == 0)
    return false;
  size -= 2; // no ", " after the last
  char* out = static_cast<char*>(arena.allocate(size, 1));
  if (out == nullptr)
    return false;
  std::size_t at = 0;
  for (std::size_t i = 0; i < methods.size(); ++i) {
    if (!(bits & (std::uint32_t{1} << i)))
      continue;
    if (at != 0) {
      std::memcpy(out + at, ", ", 2);
      at += 2;
    }
    std::memcpy(out + at, methods[i].data(), methods[i].size());
    at += methods[i].size();
  }
  return rs.add_field("Allow", {out, size});
}

void use_text_head(http::response& rs, std::span<const http::prepared_view> heads) noexcept {
  for (const http::prepared_view& head : heads)
    if (head.status == rs.status) {
      (void)rs.use(head);
      return;
    }
}

std::uint16_t find_field(const http::request_head& head, std::string_view name,
                         std::string_view& out_value, bool& out_present) noexcept {
  for (const http::field& each : head.all_fields()) {
    if (each.name.size() != name.size())
      continue;
    bool same = true;
    for (std::size_t i = 0; same && i < name.size(); ++i) {
      const char c = each.name[i];
      same = (c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c) == name[i];
    }
    if (!same)
      continue;
    if (out_present)
      return 400;
    out_value = each.value;
    out_present = true;
  }
  return 0;
}

bool standard_method(std::string_view method) noexcept {
  static constexpr std::string_view known[] = {"GET",     "HEAD",    "POST",  "PUT",  "DELETE",
                                               "CONNECT", "OPTIONS", "TRACE", "PATCH"};
  for (const std::string_view k : known)
    if (k == method)
      return true;
  return false;
}

} // namespace vtr::web::detail
