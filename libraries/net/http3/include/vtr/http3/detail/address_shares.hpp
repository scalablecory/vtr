// How many live connections each client address has, for
// server_config::max_connections_per_address: a record for each address that has any, from the
// server's heap, found by the address's bits. Each step down reads one more bit, the last of the
// address first since neighbours differ there, so a search takes about log2(n) steps and never
// more than the 128 that an address has, whatever addresses strangers choose.
#pragma once

#include <cstddef>
#include <new>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>

namespace vtr::http3::detail {

class address_shares {
public:
  struct share {
    io::ipv6_address address;
    std::size_t live = 0; // connections
    share* below[2] = {};
  };

  explicit address_shares(alloc::arena_memory& memory) noexcept : memory_(&memory) {}
  address_shares(const address_shares&) = delete;
  address_shares& operator=(const address_shares&) = delete;
  ~address_shares() { VTR_ASSERT(root_ == nullptr); }

  // The record of `address`, made when there is none (its `live` is then 0: the caller counts
  // it up, or calls give()), or null without memory.
  [[nodiscard]] share* find(const io::ipv6_address& address) noexcept {
    share** const at = place_of(address);
    if (*at == nullptr) {
      void* const place = memory_->take(memory_->ctx, sizeof(share), alignof(share));
      if (place == nullptr)
        return nullptr;
      *at = ::new (place) share{.address = address};
    }
    return *at;
  }
  // Frees `of` when no connection is counted there.
  void give(share& of) noexcept {
    if (of.live != 0)
      return;
    share** const at = place_of(of.address);
    // Any leaf below it can take its place: their addresses end with the same bits.
    share** leaf = at;
    while ((*leaf)->below[0] != nullptr || (*leaf)->below[1] != nullptr)
      leaf = &(*leaf)->below[(*leaf)->below[0] == nullptr ? 1 : 0];
    share* const instead = *leaf;
    *leaf = nullptr;
    if (instead != &of) {
      instead->below[0] = of.below[0];
      instead->below[1] = of.below[1];
      *at = instead;
    }
    of.~share();
    memory_->give(memory_->ctx, &of, sizeof(share), alignof(share));
  }

private:
  // The pointer to the record of `address`, or the empty one where it belongs.
  share** place_of(const io::ipv6_address& address) noexcept {
    share** at = &root_;
    for (std::size_t bit = 0; *at != nullptr && (*at)->address != address; ++bit)
      at = &(*at)->below[address.bytes[15 - bit / 8] >> (bit % 8) & 1];
    return at;
  }

  alloc::arena_memory* memory_;
  share* root_ = nullptr;
};

} // namespace vtr::http3::detail
