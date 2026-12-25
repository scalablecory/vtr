// Groups of registers that a device has several times, as a DMA controller has a group for each
// channel. The registers are written down once, with offsets from the start of a group:
//
//   using channels = array<0x100, 0x40, 8>; // eight groups, 0x40 apart, the first at 0x100
//   struct control : reg<0x0c, std::uint32_t, access::rw> { ... };
//   at(dma, channels{}, 3).set(control::enable(true)); // at 0x100 + 3 * 0x40 + 0x0c
//
// `at` gives a block like any other: a driver of one channel can keep it.
#pragma once

#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::regs {

// Where a device has its groups: `Count` of them, `Stride` bytes apart, the first at `First`.
template <std::uint32_t First, std::uint32_t Stride, std::uint32_t Count>
struct array {
  static constexpr std::uint32_t first = First, stride = Stride, count = Count;
  static_assert(Stride > 0 && Count > 0, "an array has room for something");
  static_assert(First + std::uint64_t{Stride} * Count <= 0x1'0000'0000,
                "a register's offset has 32 bits");
};

// A bus that adds a number to each offset, and passes the access on.
template <bus Inner>
class offset_bus {
public:
  constexpr offset_bus(Inner inner, std::uint32_t by) noexcept : inner_(inner), by_(by) {}
  template <word T>
  T read(std::uint32_t off) noexcept {
    return inner_.template read<T>(by_ + off);
  }
  template <word T>
  void write(std::uint32_t off, T raw) noexcept {
    inner_.template write<T>(by_ + off, raw);
  }

private:
  [[no_unique_address]] Inner inner_;
  std::uint32_t by_;
};

// Group `index` of `device`, with a copy of its bus. Panics if there are not so many. A register
// that lies past the end of its group is the next group's: its offset is not checked.
template <bus B, std::uint32_t First, std::uint32_t Stride, std::uint32_t Count>
[[nodiscard]] block<offset_bus<B>> at(block<B>& device, array<First, Stride, Count>,
                                      std::uint32_t index) noexcept {
  if (index >= Count)
    panic("regs::at: the device has fewer groups of registers");
  return block<offset_bus<B>>(offset_bus<B>(device.bus(), First + Stride * index));
}

} // namespace vtr::regs
