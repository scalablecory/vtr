// The DMA domain of the register model (sim_xhci.hpp): what the driver mapped, and the only
// way the model reaches memory. Not for images.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>

namespace vtr::xhci::testing {

// A coherent DMA domain over host memory whose bus addresses are the host pointers, or
// those `place` says; every live mapping is kept, and the model reaches memory only through
// one.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = machine::dma_direction;
  // A mapping that lives.
  struct entry {
    const std::byte* data;
    std::size_t size;
    direction dir;
    bool fixed;
    std::uint64_t bus;
    std::vector<std::byte> copy{}; // a transfer's, with `bounce`: what the device sees
  };
  // A transfer's buffer is seen through a copy, made at map and written back at unmap, as with
  // a bounce pool: bytes a from_device mapping covers and the device does not write are lost.
  bool bounce = false;
  std::vector<entry> maps;
  long refused = 0, mismatched = 0;
  long capacity = -1; // transfer mappings available (-1: unlimited)
  bool refuse_static = false;
  std::uint64_t offset = 0; // added to every bus address (an address above 4 GiB, say)
  // Not 0: the bus address (page aligned) where the next mapping's page goes, instead of its
  // host address; each mapping moves it to the page after its last.
  std::uint64_t place = 0;

  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, direction dir) {
    if (capacity == 0) {
      ++refused;
      return std::unexpected(machine::dma_error::exhausted);
    }
    if (capacity > 0)
      --capacity;
    const auto r = machine::dma_range(buffer);
    const dma_addr at = add(r.data(), r.size(), dir, false);
    if (bounce && dir == direction::from_device)
      maps.back().copy.assign(r.size(), std::byte{0xd3});
    else if (bounce)
      maps.back().copy.assign(r.begin(), r.end());
    return at;
  }
  void unmap(const lease& buffer, direction dir) {
    const auto r = machine::dma_range(buffer);
    for (auto it = maps.begin(); it != maps.end(); ++it)
      if (!it->fixed && it->data == r.data() && it->size == r.size() && it->dir == dir) {
        if (dir != direction::to_device)
          std::copy(it->copy.begin(), it->copy.end(), r.begin());
        maps.erase(it);
        return;
      }
    ++mismatched;
  }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> memory) {
    if (refuse_static) {
      ++refused;
      return std::unexpected(machine::dma_error::unaddressable);
    }
    return add(memory.data(), memory.size(), direction::both, true);
  }
  void unmap_static(std::span<const std::byte> memory) {
    for (auto it = maps.begin(); it != maps.end(); ++it)
      if (it->fixed && it->data == memory.data() && it->size == memory.size()) {
        maps.erase(it);
        return;
      }
    ++mismatched;
  }
  // The host bytes that the `length` bytes at bus address `at` are, if one live mapping covers
  // them for the access.
  std::byte* reach(std::uint64_t at, std::size_t length, bool write) const {
    for (const auto& m : maps)
      if (at >= m.bus && at + length <= m.bus + m.size &&
          (m.dir == direction::both ||
           (write ? m.dir == direction::from_device : m.dir == direction::to_device)))
        return const_cast<std::byte*>(m.copy.empty() ? m.data : m.copy.data()) + (at - m.bus);
    return nullptr;
  }
  [[nodiscard]] long live() const { return static_cast<long>(maps.size()); }
  // The transfers' buffers among them.
  [[nodiscard]] long buffers() const {
    long n = 0;
    for (const auto& m : maps)
      n += m.fixed ? 0 : 1;
    return n;
  }

private:
  dma_addr add(const std::byte* data, std::size_t size, direction d, bool fixed) {
    const auto host = reinterpret_cast<std::uint64_t>(data);
    std::uint64_t bus = host + offset;
    if (place != 0) {
      bus = place + host % 4096;
      place = (bus + size + 4095) / 4096 * 4096;
    }
    maps.push_back({data, size, d, fixed, bus});
    return dma_addr{bus};
  }
};
static_assert(machine::dma_domain<host_dma>);

} // namespace vtr::xhci::testing
