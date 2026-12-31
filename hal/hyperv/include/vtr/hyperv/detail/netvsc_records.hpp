// Where the records of a network adapter's lane lie in their memory. Included by the source file
// of each kind of adapter, so that its start has this in line.
#pragma once

#include <cstddef>
#include <new>
#include <span>
#include <vtr/hyperv/netvsc_lane.hpp>

namespace vtr::hyperv {

template <class Owner>
void netvsc_lane<Owner>::lay_out(netvsc_slots slots) noexcept {
  std::byte* at = records_.storage();
  const auto make = [&at]<class Record>(std::span<Record>& out, std::size_t count) noexcept {
    static_assert(alignof(Record) <= alignof(netvsc_send));
    auto* const first = reinterpret_cast<Record*>(at);
    for (std::size_t i = 0; i < count; ++i)
      ::new (static_cast<void*>(first + i)) Record{};
    out = {first, count};
    at += count * sizeof(Record);
  };
  make(slots_.sends, slots.sends);
  make(slots_.transfers, slots.transfers);
  make(slots_.packet, netvsc_slots::longest_packet); // read as 8-byte words
  make(slots_.received, slots.received);
}

} // namespace vtr::hyperv
