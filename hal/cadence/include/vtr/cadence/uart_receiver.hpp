// The Cadence UART as a serial::receiver (<vtr/serial/receiver.hpp>), so that serial::port gives a
// program its lines:
//
//   serial::port<cadence::uart_receiver<registers>> port(time, registers(at));
//   if (!port.uart().init(clock_hz, 115'200)) ...   // cadence::uart's
//   port.start();
//
// It is the UART too: put() sends. get() and receive() take characters, and are not to be mixed
// with this.
//
// The UART says that a character was damaged or lost, and not which (the channel interrupt status,
// UG1085; Linux's xilinx_uartps.c has the bits). So each such flaw costs every line that is taken
// with it, and a BREAK, which is a framing error here, does too.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/cadence/uart.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/serial/receiver.hpp>

namespace vtr::cadence {

// The UART, received from as serial::port does (above).
template <regs::bus B>
class uart_receiver : public uart<B> {
public:
  explicit uart_receiver(B bus) noexcept : uart<B>(bus), r_(bus) {}

  // As uart::init(), which empties the FIFO: the rest of a line that waited there may come much
  // later, so that is told as a loss. One that comes in the middle of this is lost without a word:
  // the rest of its line comes at once, which who listens next has to allow for.
  bool init(std::uint64_t clock_hz, std::uint32_t baud) noexcept {
    if (this->get() >= 0)
      flaws_ |= overrun;
    if (!uart<B>::init(clock_hz, baud))
      return false;
    baud_ = baud;
    return true;
  }

  [[nodiscard]] std::uint32_t baud() const noexcept { return baud_; }
  void listen(bool on) noexcept {
    if (!on)
      return r_.template write<uart_regs::idr>(uart_regs::int_all);
    r_.template write<uart_regs::rxwm>(1); // at each character, as uart's own interrupt
    // The flags of old interrupts are cleared with those of what went wrong, which are kept.
    flaws_ |= this->ack() & (overrun | damaged);
    r_.template write<uart_regs::ier>(uart_regs::int_rtrig);
  }

  std::optional<serial::character> take() noexcept {
    int got = this->get();
    if (got < 0) {
      // Acknowledged before the last look: what comes after that raises an interrupt again. A flaw
      // that is told by now may be of a character that came with it, so that one is given first.
      flaws_ |= this->ack() & (overrun | damaged);
      got = this->get();
    }
    if (got >= 0)
      return serial::character{static_cast<char>(got)};
    if (flaws_ == 0)
      return std::nullopt;
    const bool lost = (flaws_ & overrun) != 0;
    flaws_ = 0;
    return serial::character{0, lost ? serial::flaw::lost : serial::flaw::damaged, false};
  }

private:
  // Bits of the channel interrupt status: ROVR; FRAME and PARE.
  static constexpr std::uint32_t overrun = 1u << 5, damaged = 1u << 6 | 1u << 7;

  regs::block<B> r_;
  std::uint32_t baud_ = 0;  // from init()
  std::uint32_t flaws_ = 0; // that are told once the FIFO is empty
};

} // namespace vtr::cadence
