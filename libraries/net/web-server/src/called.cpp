// The names under which a server is reached (detail/called.hpp).
#include <vtr/web/detail/called.hpp>

#include <algorithm>
#include <cstddef>
#include <vtr/core/failure.hpp>
#include <vtr/web/serve_error.hpp>

namespace vtr::web::detail {

namespace {

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Labels with dots between them. An underscore is not for host names, but people use it at home,
// and browsers go there.
bool is_host_name(std::string_view name) noexcept {
  if (name.size() > 253)
    return false;
  std::string_view label;
  while (true) {
    const std::size_t dot = name.find('.');
    label = name.substr(0, dot);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
        !std::ranges::all_of(label, [](char c) {
          return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '-' ||
                 c == '_';
        }))
      return false;
    if (dot == std::string_view::npos)
      break;
    name.remove_prefix(dot + 1);
  }
  // With a number at its end it is an address to a browser, and a wrong one.
  return !std::ranges::all_of(label, is_digit);
}

} // namespace

std::optional<io::ipv6_address> address_in(std::string_view text) noexcept {
  if (text.starts_with('[') && text.ends_with(']'))
    return io::parse_ipv6(text.substr(1, text.size() - 2));
  if (const auto v4 = io::parse_ipv4(text))
    return io::ipv6_address::mapped(*v4);
  return io::parse_ipv6(text);
}

void check_names(std::span<const std::string_view> names) {
  for (const std::string_view name : names)
    if (!address_in(name) && !is_host_name(name))
      raise<invalid_argument>(serve_error::no_name);
}

bool is_among(std::span<const std::string_view> names, std::string_view host) noexcept {
  const auto address = address_in(host);
  return std::ranges::any_of(names, [&](std::string_view name) {
    return same_name(host, name) || (address && address_in(name) == address);
  });
}

} // namespace vtr::web::detail
