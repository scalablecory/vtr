// The PL011 as a serial::receiver (<vtr/serial/receiver.hpp>), so that serial::port gives a program
// its lines:
//
//   serial::port<arm::pl011::receiver<registers>> port(time, registers(at));
//   if (!port.uart().open(clock_hz, 115'200)) ...   // pl011::uart's
//   port.start();
//
// It is the UART too: put() and put_some() send. Its service(), which also takes characters, and
// pl011_stream.hpp are other ways to use the same UART, not to be mixed with this one.
//
// A damaged character and a BREAK are told at their places (DR's flags, DDI 0183 3.3.1). A loss is
// told without a place, by RIS.OERIS: DR's own overrun flag is set once the FIFO was full and
// cleared when a character finds room again, so it does not say between which two the gap is.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/arm/pl011.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/serial/receiver.hpp>

namespace vtr::arm::pl011 {

// The UART, received from as serial::port does (above).
template <regs::bus B>
class receiver : public uart<B> {
public:
  explicit receiver(B bus) noexcept : uart<B>(bus), r_(bus) {}

  // As uart::open(), but it does not interrupt before listen(true). That one loses the character
  // that waits while the FIFOs are off, and clears the flag of an overrun; the rest of the line may
  // come much later, so both are told as a loss. One that comes in the middle of this is lost
  // without a word: the rest of its line comes at once, which who listens next has to allow for.
  bool open(std::uint64_t clock_hz, std::uint32_t baud, bool loopback = false) noexcept {
    const bool loses = (!r_.template get<rxfe>() && !r_.template get<fen>()) ||
                       (r_.template read<ris>().raw() & int_oe) != 0;
    if (!uart<B>::open(clock_hz, baud, loopback))
      return false;
    listen(false);
    lost_ = lost_ || loses;
    baud_ = baud;
    return true;
  }

  [[nodiscard]] std::uint32_t baud() const noexcept { return baud_; }
  void listen(bool on) noexcept { r_.template write<imsc>(on ? int_receive : 0); }

  std::optional<serial::character> take() noexcept {
    if (r_.template get<rxfe>()) {
      // Acknowledged before the last look: what comes after that raises an interrupt again.
      const std::uint32_t status = r_.template read<ris>().raw() & int_receive;
      if (status != 0)
        r_.template write<icr>(status);
      lost_ = lost_ || (status & int_oe) != 0;
      if (r_.template get<rxfe>()) {
        if (!lost_)
          return std::nullopt;
        lost_ = false;
        return serial::character{0, serial::flaw::lost, false};
      }
    }
    const std::uint32_t got = r_.template read<dr>().raw();
    if ((got & dr_be) != 0)
      return serial::character{0, serial::flaw::line_break};
    return serial::character{static_cast<char>(got & 0xff), (got & (dr_fe | dr_pe)) != 0
                                                                ? serial::flaw::damaged
                                                                : serial::flaw::none};
  }

private:
  regs::block<B> r_;
  std::uint32_t baud_ = 0; // from open()
  bool lost_ = false;      // a loss that is told once the FIFO is empty
};

} // namespace vtr::arm::pl011
