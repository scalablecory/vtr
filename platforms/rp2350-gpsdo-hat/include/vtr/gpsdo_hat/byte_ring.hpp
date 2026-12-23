// The board's byte queues: a bounded ring between the firmware and a UART or the Pi's SPI,
// and the pump that moves one into a transmit FIFO in order. No register access of its own,
// so a host test drives it (tests/rp2350_gpsdo_hat_byte_ring_test.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::gpsdo_hat {

// A byte ring for the UARTs and the Pi's SPI (the PL011's In and Out). A byte put into a
// full one is dropped and counted (lost()).
template <std::size_t N>
class byte_ring {
public:
  bool room() const noexcept { return n_ < N; }
  void put(std::uint8_t byte) noexcept {
    if (n_ < N) {
      b_[(h_ + n_) % N] = byte;
      ++n_;
    } else {
      ++lost_;
    }
  }
  void mark_break() noexcept {}
  // The oldest byte, which stays in the ring; false when it is empty.
  bool peek(std::uint8_t& out) const noexcept {
    if (n_ == 0)
      return false;
    out = b_[h_];
    return true;
  }
  bool get(std::uint8_t& out) noexcept {
    if (!peek(out))
      return false;
    h_ = (h_ + 1) % N;
    --n_;
    return true;
  }
  bool waiting() const noexcept { return false; }
  [[nodiscard]] std::size_t size() const noexcept { return n_; }
  [[nodiscard]] std::uint64_t lost() const noexcept { return lost_; }

private:
  std::array<std::uint8_t, N> b_{};
  std::size_t h_ = 0, n_ = 0;
  std::uint64_t lost_ = 0;
};

// Moves bytes from `from` to `port` (put(byte): false when its FIFO is full), oldest first,
// until one of them stops it. A byte the port refuses stays in the ring, first in line.
// True when the ring is empty.
template <std::size_t N, class Port>
bool send_waiting(byte_ring<N>& from, Port& port) noexcept {
  std::uint8_t byte = 0;
  while (from.peek(byte)) {
    if (!port.put(byte))
      return false;
    (void)from.get(byte);
  }
  return true;
}

} // namespace vtr::gpsdo_hat
