// A machine::dma_domain for the register model (sim_sdhci.hpp) in which the device never sees
// the CPU's memory, only a copy of what is mapped: the hardest domain the concept allows. map()
// copies what the device will read; unmap() copies back what the device was to write. So a
// buffer or a table written after its map, a read looked at before its unmap, and an access
// outside a live mapping or against its direction all show. Before the device writes it, a copy
// for reading from the device holds `unwritten`.
//
// Bus addresses go up from `next`, each mapping's with its buffer's place in a cache line.
//
// For tests. Not for images.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>

namespace vtr::sdhci::testing {

// The domain (above), with what the driver has mapped.
struct bounce_dma {
  static constexpr bool coherent = false;
  static constexpr std::byte unwritten{0xd3};
  using direction = machine::dma_direction;
  // A mapping that lives: the CPU's bytes, and the copy that the device sees.
  struct entry {
    std::byte* data;
    std::uint64_t bus;
    direction dir;
    std::vector<std::byte> copy;
  };
  std::vector<entry> maps;
  std::uint64_t next = 0x4000'0000;
  std::uint64_t first = 0; // not 0: where the next mapping goes, instead of `next`
  int left = -1;           // mappings available; -1: no limit
  unsigned mismatched = 0; // unmaps of what was not mapped so

  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, direction dir) {
    if (left == 0)
      return std::unexpected(machine::dma_error::exhausted);
    if (left > 0)
      --left;
    const auto r = machine::dma_range(buffer);
    const std::uint64_t page = first != 0 ? std::exchange(first, 0) : next;
    const std::uint64_t bus = page + reinterpret_cast<std::uintptr_t>(r.data()) % 64;
    if (page == next)
      next = (bus + r.size() + 4095) / 4096 * 4096;
    entry e{r.data(), bus, dir, std::vector<std::byte>(r.size(), unwritten)};
    if (dir != direction::from_device)
      std::copy(r.begin(), r.end(), e.copy.begin());
    maps.push_back(std::move(e));
    return dma_addr{bus};
  }
  void unmap(const lease& buffer, direction dir) {
    const auto r = machine::dma_range(buffer);
    const auto it = std::find_if(maps.begin(), maps.end(), [&](const entry& e) {
      return e.data == r.data() && e.copy.size() == r.size() && e.dir == dir;
    });
    if (it == maps.end()) {
      ++mismatched;
      return;
    }
    if (dir != direction::to_device)
      std::copy(it->copy.begin(), it->copy.end(), r.begin());
    maps.erase(it);
  }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte>) {
    return std::unexpected(machine::dma_error::unaddressable);
  }
  void unmap_static(std::span<const std::byte>) { ++mismatched; }

  // The device's `size` bytes at `address`, to write or to read; nullptr: not mapped so.
  std::byte* reach(std::uint64_t address, std::size_t size, bool write) {
    for (entry& e : maps)
      if (address >= e.bus && address + size <= e.bus + e.copy.size() &&
          (e.dir == direction::both || (e.dir == direction::from_device) == write))
        return e.copy.data() + (address - e.bus);
    return nullptr;
  }
};
static_assert(machine::dma_domain<bounce_dma>);

} // namespace vtr::sdhci::testing
