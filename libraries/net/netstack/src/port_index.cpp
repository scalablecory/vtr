// detail::port_index's bodies (port_index.hpp): one copy an image, called when a socket or
// listener is bound or closed.
#include <bit>
#include <limits>
#include <vtr/core/panic.hpp>
#include <vtr/net/detail/port_index.hpp>

namespace vtr::net::detail {

std::size_t port_index::buckets_for(std::size_t entries) noexcept {
  if (entries == 0)
    return 0;
  if (entries > std::numeric_limits<std::size_t>::max() / 4)
    return std::numeric_limits<std::size_t>::max();
  return std::bit_ceil(2 * entries);
}

port_index::port_index(std::span<port_entry> buckets) noexcept
    : buckets_(buckets.empty() ? nullptr : buckets.data()),
      mask_(buckets.empty() ? 0 : buckets.size() - 1) {}

void port_index::insert(std::uint16_t port, port_kind kind, std::uint32_t slot) noexcept {
  VTR_ASSERT(buckets_ != nullptr);
  std::size_t i = home(port);
  while (buckets_[i].slot != port_entry::empty)
    i = (i + 1) & mask_;
  buckets_[i] = {.slot = slot, .port = port, .kind = kind};
}

void port_index::erase(std::uint16_t port, port_kind kind, std::uint32_t slot) noexcept {
  std::size_t i = home(port);
  while (buckets_[i].slot != slot || buckets_[i].kind != kind) {
    VTR_ASSERT(buckets_[i].slot != port_entry::empty); // erased only what was inserted
    i = (i + 1) & mask_;
  }
  // Backward-shift deletion: later entries of the cluster move into the hole when their home
  // bucket allows it, so a probe never needs a tombstone.
  for (std::size_t j = (i + 1) & mask_; buckets_[j].slot != port_entry::empty;
       j = (j + 1) & mask_) {
    const std::size_t at = home(buckets_[j].port);
    // Movable if its home is not in the cyclic range (i, j].
    const bool in_range = i <= j ? (at > i && at <= j) : (at > i || at <= j);
    if (!in_range) {
      buckets_[i] = buckets_[j];
      i = j;
    }
  }
  buckets_[i] = {};
}

} // namespace vtr::net::detail
