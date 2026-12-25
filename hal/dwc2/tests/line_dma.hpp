// host_dma (sim_dwc2.hpp) as a domain that is not coherent, with the loss that a shared cache
// line brings: while the device writes a mapping, a neighbour of the lease writes to the line
// they share, whose write-back puts the CPU's old copy of the device's bytes over the new ones.
// The lease's own headroom has no such neighbour. Not modelled: which of the two wins on
// silicon; here the CPU's copy always does.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <vector>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/machine/dma_lines.hpp>

namespace vtr::dwc2::testing {

struct line_dma : host_dma {
  static constexpr bool coherent = false;
  std::map<const std::byte*, std::vector<std::byte>> before; // a mapping's bytes at its map
  unsigned lost = 0; // lines shared with a neighbour whose new bytes the write-back undid

  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, direction dir) noexcept {
    const auto range = machine::dma_range(buffer);
    const auto mapped = host_dma::map(buffer, dir);
    if (mapped && dir != direction::to_device)
      before[range.data()].assign(range.begin(), range.end());
    return mapped;
  }
  void unmap(const lease& buffer, direction dir) noexcept {
    host_dma::unmap(buffer, dir);
    if (dir == direction::to_device)
      return;
    const auto range = machine::dma_range(buffer);
    const std::span<const std::byte> old = before[range.data()];
    const std::size_t line = machine::dma_line_bytes, size = range.size();
    const auto start = reinterpret_cast<std::uintptr_t>(range.data());
    const std::size_t into = start % line; // the range's first byte within its line
    if (into > buffer.headroom())
      write_back(range.first(std::min(line - into, size)), old);
    if (const std::size_t after = std::min((start + size) % line, size); after != 0)
      write_back(range.last(after), old.last(after));
  }

private:
  void write_back(std::span<std::byte> part, std::span<const std::byte> old) noexcept {
    if (std::equal(part.begin(), part.end(), old.begin()))
      return; // the device wrote nothing here
    ++lost;
    std::copy_n(old.begin(), part.size(), part.begin());
  }
};
static_assert(machine::dma_domain<line_dma>);

} // namespace vtr::dwc2::testing
