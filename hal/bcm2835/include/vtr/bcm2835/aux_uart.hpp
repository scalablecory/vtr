// The BCM2835 auxiliary mini UART (BCM2835 ARM Peripherals chapter 2): the Pi 3's and
// Zero 2 W's console UART when Bluetooth holds the PL011. Two register blocks, as the
// device tree has them: the AUX block (`brcm,bcm2835-aux`, 0x7e215000), whose enable
// register gates the mini UART and both SPIs (the device tree calls it a clock provider),
// and the mini UART's own (`brcm,bcm2835-aux-uart`, 0x7e215040).
//
// Its baud rate is derived from the VPU core clock (`clock_hz`): baud = clock / (8 *
// (divisor + 1)), so a core clock the firmware changes changes the baud rate; the caller
// passes the rate the clock reads now.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace aux_regs {
struct irq : regs::reg<0x00, std::uint32_t, regs::access::ro> {};
struct enables : regs::reg<0x04, std::uint32_t, regs::access::rw> {};
using mini_uart_enable = regs::field<enables, 0, 1>;
} // namespace aux_regs

namespace mu_regs { // offsets from the mini UART's own block (AUX + 0x40)
struct io : regs::reg<0x00, std::uint32_t, regs::access::rw> {};
struct ier : regs::reg<0x04, std::uint32_t, regs::access::rw> {};
struct iir : regs::reg<0x08, std::uint32_t, regs::access::rw> {};
struct lcr : regs::reg<0x0c, std::uint32_t, regs::access::rw> {};
struct mcr : regs::reg<0x10, std::uint32_t, regs::access::rw> {};
struct lsr : regs::reg<0x14, std::uint32_t, regs::access::ro> {};
using data_ready = regs::field<lsr, 0, 1>;
using rx_overrun = regs::field<lsr, 1, 1>; // characters were lost; any read of LSR clears it
using tx_empty = regs::field<lsr, 5, 1>;   // the FIFO takes at least one byte
using tx_idle = regs::field<lsr, 6, 1>;
struct cntl : regs::reg<0x20, std::uint32_t, regs::access::rw> {};
using rx_enable = regs::field<cntl, 0, 1>;
using tx_enable = regs::field<cntl, 1, 1>;
struct baud : regs::reg<0x28, std::uint32_t, regs::access::rw> {};
} // namespace mu_regs

// Polls on a full FIFO are bounded: a UART that never drains (clock off, divisor wrong)
// drops characters instead of hanging the machine, and counts them.
inline constexpr unsigned aux_uart_max_polls = 100000;

// The divisor register for `baud` from a `clock_hz` core clock, rounded to nearest;
// nothing for a rate the 16-bit divisor cannot reach (or a zero baud).
constexpr std::optional<std::uint32_t> mini_uart_divisor(std::uint64_t clock_hz,
                                                         std::uint32_t baud) noexcept {
  if (baud == 0)
    return std::nullopt;
  const std::uint64_t div = (clock_hz + 4ull * baud) / (8ull * baud);
  if (div < 1 || div > 0x10000)
    return std::nullopt;
  // The rate the divisor gives must be within 3% of the one asked for (a receiver
  // samples mid-bit: 8N1 tolerates about 4% in total between the two ends).
  const std::uint64_t got = clock_hz / (8 * div);
  const std::uint64_t off = got > baud ? got - baud : baud - got;
  if (off * 100 > 3ull * baud)
    return std::nullopt;
  return static_cast<std::uint32_t>(div - 1);
}

template <regs::bus Aux, regs::bus Uart>
class aux_uart {
public:
  aux_uart(Aux aux, Uart uart) noexcept : aux_(aux), r_(uart) {}

  // Enables the mini UART in the AUX block (the SPIs' bits are kept), then 8 data bits,
  // no flow control, interrupts off, and the divisor for `baud`; false if the divisor is
  // out of range (the UART is left disabled).
  bool init(std::uint64_t clock_hz, std::uint32_t baud) noexcept {
    const auto div = mini_uart_divisor(clock_hz, baud);
    if (!div) {
      aux_.template set<aux_regs::mini_uart_enable>(0); // the firmware may have had it on
      return false;
    }
    aux_.template set<aux_regs::mini_uart_enable>(1);
    r_.template write<mu_regs::cntl>(0);
    r_.template write<mu_regs::ier>(0);
    r_.template write<mu_regs::lcr>(3); // 8 bits (both bits: the datasheet's errata)
    r_.template write<mu_regs::mcr>(0);
    r_.template write<mu_regs::iir>(0xc6); // clear both FIFOs
    r_.template write<mu_regs::baud>(*div);
    r_.template write<mu_regs::cntl>(3); // receiver and transmitter on
    return true;
  }
  // Whether the transmit FIFO takes a character now, and the write for a caller that knows
  // it does: for a writer with a wait of its own (a console's machine::serial_line).
  [[nodiscard]] bool room() noexcept { return line_status().template get<mu_regs::tx_empty>(); }
  void send(char byte) noexcept { r_.template write<mu_regs::io>(static_cast<std::uint8_t>(byte)); }
  // Whether all that was sent has left the pin: the FIFO is empty and the transmitter at rest.
  [[nodiscard]] bool drained() noexcept { return line_status().template get<mu_regs::tx_idle>(); }
  // Waits for room, for each character anew. True if the character went into the FIFO.
  bool put(char c) noexcept {
    for (unsigned i = 0; !room(); ++i)
      if (i == aux_uart_max_polls) {
        ++dropped_;
        return false;
      }
    send(c);
    return true;
  }
  // A received character, or -1 when the receive FIFO is empty.
  int get() noexcept {
    if (!line_status().template get<mu_regs::data_ready>())
      return -1;
    return static_cast<int>(r_.template read<mu_regs::io>().raw() & 0xff);
  }
  // Characters put() gave up on.
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }
  // Times the receive FIFO was found to have overrun (each lost one character or more). Only
  // room(), put() and get() look.
  [[nodiscard]] std::uint64_t overruns() const noexcept { return overruns_; }

private:
  // The one place that reads LSR, whose overrun bit the read clears.
  auto line_status() noexcept {
    const auto status = r_.template read<mu_regs::lsr>();
    overruns_ += status.template get<mu_regs::rx_overrun>();
    return status;
  }

  regs::block<Aux> aux_;
  regs::block<Uart> r_;
  std::uint64_t dropped_ = 0, overruns_ = 0;
};

} // namespace vtr::bcm2835
