// Arm CMSDK APB UART (DDI 0479, "Cortex-M System Design Kit", section 4.3) transmit side,
// over a regs bus: the console of the MPS2 boards. init sets the baud divider (the UART
// sends nothing below 16) and enables the transmitter with its interrupts off (the console
// polls).
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::cortex_m::cmsdk_uart {

struct data : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
struct state : regs::reg<0x004, std::uint32_t, regs::access::rw> {};
using tx_full = regs::field<state, 0, 1, regs::access::ro>;
using tx_overrun = regs::field<state, 2, 1, regs::access::w1c>;
struct ctrl : regs::reg<0x008, std::uint32_t, regs::access::rw> {};
using tx_enable = regs::field<ctrl, 0, 1>;
using tx_interrupt = regs::field<ctrl, 2, 1>;
using rx_interrupt = regs::field<ctrl, 3, 1>;
struct bauddiv : regs::reg<0x010, std::uint32_t, regs::access::rw> {};

inline constexpr std::uint32_t min_divider = 16; // DDI 0479 4.3.2: below 16 it stalls

// Polls on a full buffer are bounded: a UART that never drains (absent, or clock-gated)
// drops characters instead of hanging the machine.
inline constexpr unsigned max_polls = 100000;

template <regs::bus B>
class uart {
public:
  explicit uart(B bus) noexcept : r_(bus) {}
  // `divider` = peripheral clock / baud rate, at least min_divider.
  void init(std::uint32_t divider) noexcept {
    r_.template write<ctrl>(0);
    r_.template write<bauddiv>(divider < min_divider ? min_divider : divider);
    r_.template modify<ctrl>([](auto& v) {
      v.template set<tx_enable>(1).template set<tx_interrupt>(0).template set<rx_interrupt>(0);
    });
  }
  // Whether the transmit buffer takes a character now, and the write for a caller that knows
  // it does: for a writer with a wait of its own (a console's machine::serial_line).
  [[nodiscard]] bool room() noexcept { return !r_.template get<tx_full>(); }
  void send(char byte) noexcept { r_.template write<data>(static_cast<std::uint8_t>(byte)); }
  // Waits for room, for each character anew. True if the character went into the buffer.
  bool put(char c) noexcept {
    for (unsigned i = 0; !room(); ++i)
      if (i == max_polls) {
        ++dropped_;
        return false;
      }
    send(c);
    return true;
  }
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

private:
  regs::block<B> r_;
  std::uint64_t dropped_ = 0;
};

} // namespace vtr::cortex_m::cmsdk_uart
