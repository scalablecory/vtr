// The mini UART as a serial::receiver (<vtr/serial/receiver.hpp>), so that serial::port gives a
// program its lines:
//
//   serial::port<bcm2835::mini_uart_receiver<registers, registers>> port(time, aux, mini_uart);
//   if (!port.uart().init(core_clock_hz, 115'200)) ...   // aux_uart's
//   port.start();
//
// It is the UART too: put() sends. get() takes characters, and is not to be mixed with this.
//
// It holds 8 characters, 0.7 ms at 115,200 baud, and a loop that is busy for longer loses some. It
// has no parity, and tells neither a framing error nor a BREAK (BCM2835 ARM Peripherals, 2.2): ON A
// NOISY CABLE A DAMAGED CHARACTER LOOKS LIKE A GOOD ONE, and a wrong number like a right one. Take
// the PL011 for numbers that matter, which tells of all three. A zero is told as damaged: it is no
// character of a line, and what this UART makes of a BREAK.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/bcm2835/aux_uart.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/serial/receiver.hpp>

namespace vtr::bcm2835 {

// The mini UART, received from as serial::port does (above).
template <regs::bus Aux, regs::bus Uart>
class mini_uart_receiver : public aux_uart<Aux, Uart> {
public:
  mini_uart_receiver(Aux aux, Uart uart) noexcept
      : aux_uart<Aux, Uart>(aux, uart), aux_(aux), r_(uart) {}

  // As aux_uart::init(), which empties the FIFO: the rest of a line that waited there may come much
  // later, so that is told as a loss. One that comes in the middle of this is lost without a word:
  // the rest of its line comes at once, which who listens next has to allow for.
  bool init(std::uint64_t clock_hz, std::uint32_t baud) noexcept {
    if (aux_.template get<aux_regs::mini_uart_enable>() && this->get() >= 0)
      lost_ = true;
    if (!aux_uart<Aux, Uart>::init(clock_hz, baud))
      return false;
    baud_ = baud;
    return true;
  }

  [[nodiscard]] std::uint32_t baud() const noexcept { return baud_; }
  // The interrupt stays for as long as a character waits: nothing is to be acknowledged. Bit 0 is
  // the receiver's, though the manual (2.2.2) says bit 1. Linux's 8250 driver, which runs this
  // UART, sets bit 2 with it.
  void listen(bool on) noexcept { r_.template write<mu_regs::ier>(on ? 0b101u : 0u); }

  std::optional<serial::character> take() noexcept {
    if (const int got = this->get(); got >= 0)
      return serial::character{static_cast<char>(got),
                               got == 0 ? serial::flaw::damaged : serial::flaw::none};
    if (this->overruns() == told_ && !lost_)
      return std::nullopt;
    told_ = this->overruns();
    lost_ = false;
    return serial::character{0, serial::flaw::lost, false};
  }

private:
  regs::block<Aux> aux_;
  regs::block<Uart> r_;
  std::uint32_t baud_ = 0; // from init()
  bool lost_ = false;      // by init()
  std::uint64_t told_ = 0; // of overruns()
};

} // namespace vtr::bcm2835
