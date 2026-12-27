// The bodies of vtr/neighbors/service.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/mdns/shown_text.hpp>
#include <vtr/mdns/text_entries.hpp>
#include <vtr/neighbors/service.hpp>

namespace vtr::net {

inline service_text::~service_text() {
  if (kept_ != nullptr && --kept_->users == 0)
    alloc::default_pool{}.deallocate(kept_, sizeof(head) + std::size_t{2} * kept_->size,
                                     alignof(head));
}

inline std::optional<service_text> service_text::keep(std::string_view data) noexcept {
  service_text out;
  if (data.empty())
    return out;
  void* const block = alloc::default_pool{}.allocate(sizeof(head) + 2 * data.size(), alignof(head));
  if (block == nullptr)
    return std::nullopt;
  out.kept_ = ::new (block) head{1, static_cast<std::uint32_t>(data.size()), 0};
  std::memcpy(out.bytes(), data.data(), data.size());
  // Each string is as long as it was, or shorter. One whose key is none is left out: with question
  // marks in it, it would look like one.
  char* const shown = out.bytes() + data.size();
  mdns::each_string(data, [&](std::string_view each) {
    const std::string_view with_size(each.data() - 1, each.size() + 1);
    if (!mdns::entry_of(with_size, each.substr(0, each.find('='))))
      return true;
    char* const at = shown + out.kept_->shown;
    const std::size_t size =
        mdns::shown_text({reinterpret_cast<const std::uint8_t*>(each.data()), each.size()}, at + 1);
    at[0] = static_cast<char>(size);
    out.kept_->shown += static_cast<std::uint32_t>(1 + size);
    return true;
  });
  return out;
}

inline service_url service::url(std::string_view path) const {
  if (path.size() > service_url::max_path)
    vtr::raise<vtr::invalid_argument>(vtr::errc::message_too_long);
  if (!path.starts_with('/'))
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  const std::string_view spoken(type);
  service_url out;
  out.add(spoken.starts_with("_https.") || spoken.starts_with("_ipps.") ? "https://" : "http://");
  // An address in a URL has no room for its link (RFC 3986 3.2.2).
  const io::ipv6_endpoint at = address;
  out.add(at.is_v4() ? io::text(at.v4()) : io::text(at));
  out.add(path);
  return out;
}

} // namespace vtr::net
