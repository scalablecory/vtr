// The DMA domain of the register model (sim_xhci.hpp): what the driver mapped, and the only
// way the model reaches memory.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>

namespace vtr::xhci::testing {

// A coherent DMA domain over host memory whose bus addresses are the host pointers; every
// live mapping is kept, and the model reaches memory only through one.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = machine::dma_direction;
  struct entry {
    const std::byte* data;
    std::size_t size;
    direction dir;
    bool fixed;
  };
  std::vector<entry> maps;
  long refused = 0, mismatched = 0;
  long capacity = -1; // transfer mappings available (-1: unlimited)
  bool refuse_static = false;
  std::uint64_t offset = 0; // added to every bus address (an address above 4 GiB, say)

  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, direction d) {
    if (capacity == 0) {
      ++refused;
      return std::unexpected(machine::dma_error::exhausted);
    }
    if (capacity > 0)
      --capacity;
    const auto r = machine::dma_range(buffer);
    maps.push_back({r.data(), r.size(), d, false});
    return dma_addr{reinterpret_cast<std::uint64_t>(r.data()) + offset};
  }
  void unmap(const lease& buffer, direction d) {
    const auto r = machine::dma_range(buffer);
    for (auto it = maps.begin(); it != maps.end(); ++it)
      if (!it->fixed && it->data == r.data() && it->size == r.size() && it->dir == d) {
        maps.erase(it);
        return;
      }
    ++mismatched;
  }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> s) {
    if (refuse_static) {
      ++refused;
      return std::unexpected(machine::dma_error::unaddressable);
    }
    maps.push_back({s.data(), s.size(), direction::both, true});
    return dma_addr{reinterpret_cast<std::uint64_t>(s.data()) + offset};
  }
  void unmap_static(std::span<const std::byte> s) {
    for (auto it = maps.begin(); it != maps.end(); ++it)
      if (it->fixed && it->data == s.data() && it->size == s.size()) {
        maps.erase(it);
        return;
      }
    ++mismatched;
  }
  // The host bytes of [a, a + n), if one live mapping covers them for the access.
  std::byte* reach(std::uint64_t a, std::size_t n, bool write) const {
    const std::uint64_t h = a - offset;
    for (const auto& m : maps) {
      const auto base = reinterpret_cast<std::uint64_t>(m.data);
      if (h >= base && h + n <= base + m.size &&
          (m.dir == direction::both ||
           (write ? m.dir == direction::from_device : m.dir == direction::to_device)))
        return reinterpret_cast<std::byte*>(h);
    }
    return nullptr;
  }
  [[nodiscard]] long live() const { return static_cast<long>(maps.size()); }
};
static_assert(machine::dma_domain<host_dma>);

} // namespace vtr::xhci::testing
