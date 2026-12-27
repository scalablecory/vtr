// A web address taken apart, and the fields that go along (detail/place.hpp).
#include <algorithm>
#include <cstring>
#include <vtr/uri/origin.hpp>
#include <vtr/uri/uri.hpp>
#include <vtr/web/detail/open_answer.hpp>
#include <vtr/web/detail/place.hpp>

namespace vtr::web::detail {

namespace {
constexpr bool one_of(std::string_view name, std::span<const std::string_view> names) noexcept {
  return std::ranges::any_of(names,
                             [&](std::string_view each) { return http::iequal(name, each); });
}
bool describes_a_body(std::string_view name) noexcept {
  return name.size() > 8 && http::iequal(name.substr(0, 8), "Content-");
}
// What another origin may know: nothing here says who the program is. A key in a field of the
// program's own (X-Api-Key) is none of these.
constexpr std::string_view harmless[] = {"Accept", "Accept-Language", "Accept-Encoding", "Range",
                                         "User-Agent"};
// Not the program's to write (place.hpp says why); http refuses three more.
constexpr std::string_view not_the_programs[] = {
    "Host", "TE", "Upgrade", "Keep-Alive", "Proxy-Connection", "Expect", "Trailer"};
// Of the control characters a value may have the tab alone (RFC 9110 5.5).
bool is_clean(std::string_view value) noexcept {
  return std::ranges::none_of(value, [](char c) {
    const auto octet = static_cast<unsigned char>(c);
    return (octet < 0x20 && c != '\t') || octet == 0x7f;
  });
}
} // namespace

std::expected<place, error> place_of(std::string_view address, alloc::arena& words) noexcept {
  const auto parts = uri::parse(address);
  if (!parts)
    return std::unexpected(error::bad_address);
  place out;
  out.secure = http::iequal(parts->scheme, "https");
  const std::string_view host = parts->host();
  const std::uint16_t port = parts->port().value_or(0);
  if ((!out.secure && !http::iequal(parts->scheme, "http")) || host.empty() || port == 0)
    return std::unexpected(error::bad_address);
  if (host.contains('%'))
    return std::unexpected(error::bad_address);
  out.port = port;
  const bool literal = host.starts_with('[');
  out.name = literal ? host.substr(1, host.size() - 2) : host;
  // The authority without a name and password ends in the port, when there is one.
  out.host = host;
  if (port != uri::usual_port(parts->scheme))
    out.host =
        parts->authority.substr(static_cast<std::size_t>(host.data() - parts->authority.data()));

  const std::size_t query = parts->has_query ? parts->query.size() + 1 : 0;
  if (!parts->path.empty()) {
    out.target = {parts->path.data(), parts->path.size() + query}; // the query follows it
    return out;
  }
  if (query == 0) {
    out.target = "/";
    return out;
  }
  auto* const made = static_cast<char*>(words.allocate(1 + query, 1));
  if (made == nullptr)
    return std::unexpected(error::no_memory);
  made[0] = '/';
  std::memcpy(made + 1, parts->query.data() - 1, query); // with its '?'
  out.target = {made, 1 + query};
  return out;
}

std::size_t head_bytes(std::string_view method, const place& to,
                       const http::prepared_view& image) noexcept {
  // "METHOD target HTTP/1.1", "Host: host" and "Content-Length: " with 20 digits, with their
  // line ends and the empty line. http asks for the same room.
  return method.size() + 1 + to.target.size() + 11 + 6 + to.host.size() + 2 + image.image.size() +
         38 + 2;
}

bool is_method(std::string_view text) noexcept {
  return !text.empty() && text != "CONNECT" && text != "TRACE" &&
         std::ranges::all_of(text, http::is_tchar);
}
bool is_safe(std::string_view method) noexcept { return method == "GET" || method == "HEAD"; }
bool has_a_body(std::string_view method) noexcept {
  return method == "POST" || method == "PUT" || method == "PATCH";
}

std::optional<time::duration> announced_pause(std::string_view field) noexcept {
  while (!field.empty()) {
    const std::size_t end = std::min(field.find(','), field.size());
    std::string_view one = field.substr(0, end);
    field.remove_prefix(std::min(end + 1, field.size()));
    one.remove_prefix(std::min(one.find_first_not_of(" \t"), one.size()));
    constexpr std::string_view name = "timeout=";
    if (one.size() <= name.size() || !http::iequal(one.substr(0, name.size()), name))
      continue;
    std::int64_t seconds = 0;
    for (const char digit : one.substr(name.size())) {
      if (digit < '0' || digit > '9')
        break;
      seconds = std::min<std::int64_t>(seconds * 10 + (digit - '0'), 1'000'000);
    }
    const time::duration said = time::seconds(seconds);
    return said - std::min(time::seconds(1), said / 2);
  }
  return std::nullopt;
}

bool becomes_get(int status, std::string_view method) noexcept {
  return (status == 303 && method != "HEAD") ||
         ((status == 301 || status == 302) && method == "POST");
}

bool is_redirect(int status) noexcept {
  return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

int early_status(std::string_view text) noexcept {
  // "HTTP/1.1 100 "
  while (text.size() >= 12 && text.starts_with("HTTP/1.")) {
    int status = 0;
    for (const char digit : text.substr(9, 3)) {
      if (digit < '0' || digit > '9')
        return 0;
      status = status * 10 + (digit - '0');
    }
    if (status / 100 != 1 || status == 101)
      return status;
    const std::size_t end = text.find("\r\n\r\n");
    if (end == std::string_view::npos)
      return 0;
    text.remove_prefix(end + 4);
  }
  return 0;
}

http::prepared_view image_of(std::span<const http::field> fields, going_along which,
                             alloc::arena& words) {
  const auto kept = words.make_array<http::field>(fields.size());
  if (!kept)
    raise_error(error::no_memory);
  std::size_t count = 0, size = 0;
  for (const http::field& each : fields) {
    if (one_of(each.name, not_the_programs) || !is_clean(each.value))
      raise_error(error::bad_field);
    if (!which.body && describes_a_body(each.name))
      continue;
    if (!which.same_origin && !describes_a_body(each.name) && !one_of(each.name, harmless))
      continue;
    kept[count++] = each;
    size += each.name.size() + each.value.size() + 4;
  }
  if (size > max_request_head)
    raise_error(error::request_too_large);
  auto* const room = static_cast<char*>(words.allocate(size + 1, 1));
  if (room == nullptr)
    raise_error(error::no_memory);
  const auto image =
      http::prepare_into(kept.first(count), {room, size}, http::prepared_for::request);
  if (!image)
    raise_error(error::bad_field);
  return *image;
}

} // namespace vtr::web::detail
