// Addresses that are not pointers, one type per address space (decision 0039): CPU
// physical (`phys_addr`), PCI bus (`bus_addr`, what a BAR holds) and memory as one device
// sees it (`dma_addr`). None converts to another implicitly; an `address_window` is the
// one way across, and it refuses a range it does not wholly contain. Virtual addresses
// stay pointers, MMIO the volatile pointer a mapper returns.
#pragma once

#include <compare>
#include <cstdint>
#include <optional>

namespace vtr {

template <class Tag>
struct address {
  std::uint64_t value = 0;

  constexpr address() noexcept = default;
  constexpr explicit address(std::uint64_t v) noexcept : value(v) {}

  friend constexpr bool operator==(address, address) noexcept = default;
  friend constexpr auto operator<=>(address, address) noexcept = default;

  // An offset within the same space. Wraps like the integer; use checked_end to test a
  // range first.
  [[nodiscard]] constexpr address operator+(std::uint64_t off) const noexcept {
    return address{value + off};
  }
  // The distance from `base` (this >= base).
  [[nodiscard]] constexpr std::uint64_t operator-(address base) const noexcept {
    return value - base.value;
  }
  // The address one past [this, this + size), or nothing when that wraps past 2^64 (a
  // range ending exactly at 2^64 has no representable end and is refused too).
  [[nodiscard]] constexpr std::optional<address> checked_end(std::uint64_t size) const noexcept {
    if (size > ~std::uint64_t{0} - value)
      return std::nullopt;
    return address{value + size};
  }
};

using phys_addr = address<struct phys_space>;
using bus_addr = address<struct bus_space>;
using dma_addr = address<struct dma_space>;

// [from, from + size) in one space is [to, to + size) in another. A window of size 0
// translates nothing.
template <class From, class To>
struct address_window {
  From from{};
  To to{};
  std::uint64_t size = 0;

  // The identity over every address but the last (2^64 - 1 bytes from 0).
  [[nodiscard]] static constexpr address_window identity() noexcept {
    return {From{0}, To{0}, ~std::uint64_t{0}};
  }

  // `a` in the other space when [a, a + len) lies inside the window (len 0 counts as 1:
  // the address itself must be inside); nothing otherwise, or when either end would wrap.
  [[nodiscard]] constexpr std::optional<To> translate(From a, std::uint64_t len) const noexcept {
    const std::uint64_t n = len == 0 ? 1 : len;
    if (a < from)
      return std::nullopt;
    const std::uint64_t off = a - from;
    if (off >= size || n > size - off)
      return std::nullopt;
    if (!to.checked_end(off + n))
      return std::nullopt;
    return to + off;
  }
};

} // namespace vtr
