// Where a link leads, and whether that is on the same site: for uri_links and uri_login.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/uri.hpp>

// guide: page_of
// The page that `link` leads to when it stands on the page `base`, tidied up by normalize.
// Empty: it is no address, or a very long one.
inline std::optional<std::string> page_of(std::string_view base, std::string_view link) {
  std::byte room[8192];
  vtr::alloc::arena arena(room);
  link = link.substr(0, link.find('#')); // the place within the page
  const auto whole = vtr::uri::resolve(base, link, arena);
  if (!whole)
    return std::nullopt;
  const auto tidy = vtr::uri::normalize(*whole, arena);
  if (!tidy)
    return std::nullopt;
  return std::string(*tidy);
}

// Whether `page` is on the server of `home`: same scheme, host and port, and no name and
// password in front of them. Both are results of page_of.
inline bool same_site(std::string_view page, std::string_view home) {
  const auto left = vtr::uri::parse(page), right = vtr::uri::parse(home);
  if (!left || !right || left->scheme != right->scheme)
    return false;
  const auto one = vtr::uri::parse_authority(left->authority);
  const auto other = vtr::uri::parse_authority(right->authority);
  return one && other && !one->host.empty() && !one->has_userinfo && one->host == other->host &&
         one->port == other->port;
}
// guide: end
