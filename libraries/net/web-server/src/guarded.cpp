// What the pages behind a password say to caches.
#include <vtr/web/detail/guarded.hpp>

#include <algorithm>
#include <string_view>

namespace vtr::web::detail {

namespace {

constexpr std::string_view cache_field = "Cache-Control";

// The set that a response uses, which only http's server can see from the outside.
struct used_set : http::response_fields {
  static const http::prepared_view& of(const http::response_fields& rs) noexcept {
    return rs.*(&used_set::prepared_);
  }
};

bool says_so_itself(const http::response& rs) noexcept {
  if (std::ranges::any_of(
          rs.added(), [](const http::field& each) { return http::iequal(each.name, cache_field); }))
    return true;
  // Lines, each with its end; the first one may be the status.
  std::string_view lines = used_set::of(rs).image;
  while (!lines.empty()) {
    const std::size_t end = std::min(lines.find('\n'), lines.size() - 1);
    const std::string_view name = lines.substr(0, std::min(lines.find(':'), end));
    if (http::iequal(name, cache_field))
      return true;
    lines.remove_prefix(end + 1);
  }
  return false;
}

} // namespace

void keep_private(http::response& rs) noexcept {
  if (!says_so_itself(rs))
    (void)rs.add_field(cache_field, "private, no-cache");
}

} // namespace vtr::web::detail
