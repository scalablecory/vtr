// A web address taken apart, and the fields that go along (detail/place.hpp).
#include <algorithm>
#include <cstring>
#include <vtr/uri/origin.hpp>
#include <vtr/uri/uri.hpp>
#include <vtr/web/detail/open_answer.hpp>
#include <vtr/web/detail/place.hpp>

namespace vtr::web::detail {

namespace {
// The most that a request's head may be; exchange.hpp's client has the same.
constexpr std::size_t max_fields_image = 8192;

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
} // namespace

place place_of(std::string_view address, alloc::arena& words) {
  const auto parts = uri::parse(address);
  if (!parts)
    raise_error(error::bad_address);
  place out;
  out.secure = http::iequal(parts->scheme, "https");
  const std::string_view host = parts->host();
  const std::uint16_t port = parts->port().value_or(0);
  if ((!out.secure && !http::iequal(parts->scheme, "http")) || host.empty() || port == 0)
    raise_error(error::bad_address);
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
    raise_error(error::no_memory);
  made[0] = '/';
  std::memcpy(made + 1, parts->query.data() - 1, query); // with its '?'
  out.target = {made, 1 + query};
  return out;
}

bool is_method(std::string_view text) noexcept {
  return !text.empty() && text != "CONNECT" && std::ranges::all_of(text, http::is_tchar);
}
bool is_safe(std::string_view method) noexcept { return method == "GET" || method == "HEAD"; }
bool has_a_body(std::string_view method) noexcept {
  return method == "POST" || method == "PUT" || method == "PATCH";
}

bool becomes_get(int status, std::string_view method) noexcept {
  return (status == 303 && method != "HEAD") ||
         ((status == 301 || status == 302) && method == "POST");
}

bool is_redirect(int status) noexcept {
  return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

http::prepared_view image_of(std::span<const http::field> fields, going_along which,
                             alloc::arena& words) {
  const auto kept = words.make_array<http::field>(fields.size());
  if (!kept)
    raise_error(error::no_memory);
  std::size_t count = 0, size = 0;
  for (const http::field& each : fields) {
    // The client writes Host itself; http refuses the other fields that are not the program's.
    if (http::iequal(each.name, "Host"))
      raise_error(error::bad_field);
    if (!which.body && describes_a_body(each.name))
      continue;
    if (!which.same_origin && !describes_a_body(each.name) && !one_of(each.name, harmless))
      continue;
    kept[count++] = each;
    size += each.name.size() + each.value.size() + 4;
  }
  if (size > max_fields_image)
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
