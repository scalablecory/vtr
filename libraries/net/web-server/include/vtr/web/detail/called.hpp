// What a name in web::called may be, and which hosts it means. A server that is told no names
// links nothing of src/called.cpp.
#pragma once

#include <algorithm>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>

namespace vtr::web::detail {

constexpr char lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
// Whether two host names are the same: letters may be large or small.
[[nodiscard]] constexpr bool same_name(std::string_view a, std::string_view b) noexcept {
  return std::ranges::equal(a, b, {}, lower, lower);
}

// The address that this text is: an IPv4 one, or an IPv6 one, which may stand in brackets.
[[nodiscard]] std::optional<io::ipv6_address> address_in(std::string_view text) noexcept;

// Throws: invalid_argument (serve_error::no_name) when one of `names` is neither an address nor
// what a host is called, so that every request for it would be refused.
void check_names(std::span<const std::string_view> names);

// Whether one of `names` means `host`, which is as it stands in a request: an IPv6 address has its
// brackets.
[[nodiscard]] bool is_among(std::span<const std::string_view> names,
                            std::string_view host) noexcept;

} // namespace vtr::web::detail
