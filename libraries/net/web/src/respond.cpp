// The router's responses that are not a handler's: statuses with their reason phrase, text
// bodies, a 201's Location, and the Allow field of a 405 (detail/respond.hpp).
#include <cstring>
#include <vtr/uri/uri.hpp>
#include <vtr/web/detail/heads.hpp>
#include <vtr/web/detail/respond.hpp>

namespace vtr::web::detail {

std::string_view reason_of(std::uint16_t code) noexcept {
  switch (code) {
  case 400:
    return "Bad Request\n";
  case 401:
    return "Unauthorized\n";
  case 403:
    return "Forbidden\n";
  case 404:
    return "Not Found\n";
  case 405:
    return "Method Not Allowed\n";
  case 406:
    return "Not Acceptable\n";
  case 409:
    return "Conflict\n";
  case 410:
    return "Gone\n";
  case 415:
    return "Unsupported Media Type\n";
  case 422:
    return "Unprocessable Content\n";
  case 500:
    return "Internal Server Error\n";
  case 501:
    return "Not Implemented\n";
  case 503:
    return "Service Unavailable\n";
  default:
    return code >= 500 ? "Server Error\n" : "Client Error\n";
  }
}

void write_status(http::response& rs, std::uint16_t code) noexcept {
  rs.status = code;
  if (code >= 400)
    (void)rs.write(reason_of(code)); // a reason that does not fit leaves the body empty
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

void write_location(http::response& rs, std::string_view location) noexcept {
  if (uri::parse(location).has_value() && rs.add_field("Location", location)) {
    rs.status = 201;
    return;
  }
  rs.clear_body();
  rs.content_type = http::default_content_type(); // a body type may have set its own
  write_status(rs, 500);
}

bool write_allow(http::response& rs, std::uint32_t bits, std::span<const std::string_view> methods,
                 alloc::arena_ref arena) noexcept {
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

bool standard_method(std::string_view method) noexcept {
  static constexpr std::string_view known[] = {"GET",     "HEAD",    "POST",  "PUT",  "DELETE",
                                               "CONNECT", "OPTIONS", "TRACE", "PATCH"};
  for (const std::string_view k : known)
    if (k == method)
      return true;
  return false;
}

} // namespace vtr::web::detail
