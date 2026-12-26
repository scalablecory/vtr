// Redirects (RFC 9110 10.2.2, 15.4): the next address, or why there is none.
#include <span>
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/origin.hpp>
#include <vtr/uri/redirect.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

namespace {
bool is_https(const reference& whole) noexcept {
  return detail::equals_lower(whole.scheme, "https");
}
bool is_web(const reference& whole) noexcept {
  return is_https(whole) || detail::equals_lower(whole.scheme, "http");
}
// Whether somebody can be asked there: a host, and a port from 1 to 65535.
bool has_server(const reference& whole) noexcept {
  return !whole.host().empty() && whole.port().value_or(0) != 0;
}
} // namespace

std::expected<redirect, redirect_refusal>
follow_redirect(std::string_view from, std::string_view location, alloc::arena& arena) noexcept {
  const auto old = parse(from);
  if (!old || !is_web(*old) || !has_server(*old))
    return std::unexpected(redirect_refusal::malformed);
  const auto whole = resolve(from, location, arena);
  if (!whole)
    return std::unexpected(whole.error() == outcome::no_room ? redirect_refusal::no_room
                                                             : redirect_refusal::malformed);
  auto next = parse(*whole);
  if (!next)
    return std::unexpected(redirect_refusal::malformed);
  if (!is_web(*next))
    return std::unexpected(redirect_refusal::other_scheme);
  if (!has_server(*next))
    return std::unexpected(redirect_refusal::malformed);
  if (is_https(*old) && !is_https(*next))
    return std::unexpected(redirect_refusal::insecure);

  // The grammar allows no other '@' in an authority.
  next->authority.remove_prefix(next->authority.find('@') + 1);
  if (!next->has_fragment && old->has_fragment) {
    next->fragment = old->fragment;
    next->has_fragment = true;
  }
  const std::size_t size = next->size();
  auto* out = static_cast<char*>(arena.allocate(size, 1));
  if (out == nullptr)
    return std::unexpected(redirect_refusal::no_room);
  next->write(std::span(out, size));
  const std::string_view address(out, size);
  return redirect{.address = address, .same_origin = same_origin(from, address)};
}

} // namespace vtr::uri
