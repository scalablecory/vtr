// Arm PrimeCell PL011 UART (DDI 0183) transmit side, over a regs bus: the console. The
// firmware has set the baud rate; init only makes sure the UART and its transmitter are
// on and its interrupts masked (the console polls).
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::aarch64::pl011 {

struct dr : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
struct fr : regs::reg<0x018, std::uint32_t, regs::access::ro> {};
using txff = regs::field<fr, 5, 1>; // transmit FIFO full
using busy = regs::field<fr, 3, 1>;
struct cr : regs::reg<0x030, std::uint32_t, regs::access::rw> {};
using uarten = regs::field<cr, 0, 1>;
using txe = regs::field<cr, 8, 1>;
struct imsc : regs::reg<0x038, std::uint32_t, regs::access::rw> {};

// Polls on a full FIFO are bounded: a UART that never drains (absent, or clock-gated)
// drops characters instead of hanging the machine.
inline constexpr unsigned max_polls = 100000;

template <regs::bus B>
class uart {
public:
  explicit uart(B bus) noexcept : r_(bus) {}
  void init() noexcept {
    r_.template write<imsc>(0);
    r_.template modify<cr>([](auto& v) { v.template set<uarten>(1).template set<txe>(1); });
  }
  // True if the character went into the FIFO.
  bool put(char c) noexcept {
    for (unsigned i = 0; r_.template get<txff>(); ++i)
      if (i == max_polls) {
        ++dropped_;
        return false;
      }
    r_.template write<dr>(static_cast<std::uint8_t>(c));
    return true;
  }
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

private:
  regs::block<B> r_;
  std::uint64_t dropped_ = 0;
};

} // namespace vtr::aarch64::pl011
