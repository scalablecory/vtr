// A machine::dma_domain for the tests of drivers (hosted): memory is the host's, a device address
// is the host pointer, and each mapping is held until the driver gives it back as it took it, as an
// IOMMU would hold it. A device model asks covers() before it touches memory.
//
// For a device whose addresses are not the host's (32 bits, or places that the test chooses), the
// driver has a domain of its own: vtr/xhci/testing/host_dma.hpp, vtr/dwc2/testing/sim_dwc2.hpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>

namespace vtr::machine::testing {

// The domain (above). A test sets the faults before the driver maps, and reads the counts after.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = dma_direction;
  // A lease that is mapped now.
  struct entry {
    std::size_t size;
    direction dir;
  };

  long live = 0, live_static = 0; // mappings held now: of leases, and map_static's
  long refused = 0;               // leases that were refused as exhausted
  long mismatched = 0;            // mapped twice, or given back otherwise than it was taken
  // By the first byte.
  std::map<const std::byte*, entry> held;
  std::map<const std::byte*, std::size_t> held_static;

  // --- faults and kinds of domain ---
  long capacity = -1;            // lease mappings available (-1: unlimited)
  bool refuse_static = false;    // memory outside the device's reach
  std::uint64_t static_bias = 0; // added to the addresses of map_static (a translating domain)
  std::uint64_t lease_bias = 0;  // added to those of leases
  // A lease's mapping is a copy, made at map and written back at unmap, as with a bounce pool:
  // bytes that a from_device mapping covers and the device does not write are lost. covers()
  // knows the leases and not the copies.
  bool bounce = false;
  std::map<const std::byte*, std::vector<std::byte>> copies;
  // Called at the start of every lease mapping: the device's own thread getting a turn in the
  // middle of the driver's work.
  void (*on_map)(void* ctx) = nullptr;
  void* on_map_ctx = nullptr;

  static dma_addr address_of(const void* memory) noexcept {
    return dma_addr{reinterpret_cast<std::uintptr_t>(memory)};
  }

  std::expected<dma_addr, dma_error> map(const lease& buffer, direction dir) noexcept {
    if (on_map != nullptr)
      on_map(on_map_ctx);
    if (capacity >= 0 && live >= capacity) {
      ++refused;
      return std::unexpected(dma_error::exhausted);
    }
    const auto range = dma_range(buffer);
    if (!held.emplace(range.data(), entry{range.size(), dir}).second)
      ++mismatched;
    ++live;
    const std::byte* seen = range.data();
    if (bounce) {
      auto& copy = copies[range.data()];
      copy.assign(range.begin(), range.end());
      if (dir == direction::from_device)
        std::ranges::fill(copy, std::byte{0xd3});
      seen = copy.data();
    }
    return dma_addr{address_of(seen).value + lease_bias};
  }

  void unmap(const lease& buffer, direction dir) noexcept {
    const auto range = dma_range(buffer);
    const auto it = held.find(range.data());
    if (it == held.end() || it->second.dir != dir)
      ++mismatched;
    if (it != held.end())
      held.erase(it);
    if (const auto copy = copies.find(range.data()); copy != copies.end()) {
      if (dir != direction::to_device)
        std::ranges::copy(copy->second, range.data());
      copies.erase(copy);
    }
    --live;
  }

  std::expected<dma_addr, dma_error> map_static(std::span<const std::byte> memory) noexcept {
    if (refuse_static)
      return std::unexpected(dma_error::unaddressable);
    held_static[memory.data()] = memory.size();
    ++live_static;
    return dma_addr{address_of(memory.data()).value + static_bias};
  }
  // Ends exactly a mapping that map_static made: another span (a shorter one) is a mismatch.
  void unmap_static(std::span<const std::byte> memory) noexcept {
    const auto it = held_static.find(memory.data());
    if (it == held_static.end() || it->second != memory.size())
      ++mismatched;
    if (it != held_static.end())
      held_static.erase(it);
    --live_static;
  }

  // Whether the `size` bytes at `at` lie in one mapping that the device may access in this
  // direction; and whether they lie in one of map_static's.
  bool covers(const std::byte* at, std::size_t size, direction dir) const noexcept {
    if (auto it = held.upper_bound(at); it != held.begin()) {
      --it;
      if (at + size <= it->first + it->second.size &&
          (it->second.dir == dir || it->second.dir == direction::both))
        return true;
    }
    return covers_static(at, size);
  }
  bool covers_static(const std::byte* at, std::size_t size) const noexcept {
    auto it = held_static.upper_bound(at);
    if (it == held_static.begin())
      return false;
    --it;
    return at + size <= it->first + it->second;
  }
};
static_assert(dma_domain<host_dma>);

// The same domain for something that copies the one it is given, as a pci::host does.
struct host_dma_ref {
  static constexpr bool coherent = true;
  host_dma* to;

  std::expected<dma_addr, dma_error> map(const lease& buffer, dma_direction dir) const noexcept {
    return to->map(buffer, dir);
  }
  void unmap(const lease& buffer, dma_direction dir) const noexcept { to->unmap(buffer, dir); }
  std::expected<dma_addr, dma_error> map_static(std::span<const std::byte> memory) const noexcept {
    return to->map_static(memory);
  }
  void unmap_static(std::span<const std::byte> memory) const noexcept { to->unmap_static(memory); }
};
static_assert(dma_domain<host_dma_ref>);

} // namespace vtr::machine::testing
