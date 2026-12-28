// The Cadence UART (`cdns,uart-r1p12`: Zynq-7000 and Zynq UltraScale+ MPSoC, Xilinx
// UG1085 appendix "UART"), over a regs bus: the console of QEMU's xlnx-zcu102. Polled
// transmit; receive polled or by its interrupt; 8 data bits, no parity, one stop bit.
//
// Baud rate = clock / (CD * (BDIV + 1)), CD in 1..65535 (BAUDGEN), BDIV in 4..254
// (BAUDDIV); init picks the pair closest to the asked rate.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/regs/regs.hpp>

namespace vtr::cadence::uart_regs {
struct cr : regs::reg<0x00, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t rxrst = 1u << 0, txrst = 1u << 1, rxen = 1u << 2, rxdis = 1u << 3,
                               txen = 1u << 4, txdis = 1u << 5;
struct mr : regs::reg<0x04, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t mode_8n1 = 0x20; // 8 bits, no parity (PAR 0b100), 1 stop
struct ier : regs::reg<0x08, std::uint32_t, regs::access::wo> {};
struct idr : regs::reg<0x0c, std::uint32_t, regs::access::wo> {};
struct imr : regs::reg<0x10, std::uint32_t, regs::access::ro> {};
// Channel interrupt status: latched, write 1 to clear. RTRIG (bit 0) is set when the
// receive FIFO's level reaches RXWM (an event in UG1085; QEMU sets it while the level is
// at or above); TIMEOUT (bit 8) after the receive timeout.
struct cisr : regs::reg<0x14, std::uint32_t, regs::access::rw> {};
inline constexpr std::uint32_t int_rtrig = 1u << 0, int_timeout = 1u << 8, int_all = 0x3fff;
struct baudgen : regs::reg<0x18, std::uint32_t, regs::access::rw> {};
struct rxwm : regs::reg<0x20, std::uint32_t, regs::access::rw> {};
struct sr : regs::reg<0x2c, std::uint32_t, regs::access::ro> {};
using rx_empty = regs::field<sr, 1, 1>;
using tx_empty = regs::field<sr, 3, 1>; // the FIFO; the last character may still be on the wire
using tx_full = regs::field<sr, 4, 1>;
using tx_active = regs::field<sr, 11, 1>; // one is on the wire
struct fifo : regs::reg<0x30, std::uint32_t, regs::access::rw> {};
struct bauddiv : regs::reg<0x34, std::uint32_t, regs::access::rw> {};
} // namespace vtr::cadence::uart_regs

namespace vtr::cadence {

struct baud_setting {
  std::uint32_t cd = 0, bdiv = 0;
};
// The (CD, BDIV) pair whose rate is nearest `baud` from `clock_hz`; nothing if no pair is
// within 3% (a UART that far off garbles every byte) or `baud` is 0.
constexpr std::optional<baud_setting> uart_baud(std::uint64_t clock_hz,
                                                std::uint32_t baud) noexcept {
  if (baud == 0 || clock_hz == 0)
    return std::nullopt;
  baud_setting best{};
  std::uint64_t best_err = ~std::uint64_t{0};
  for (std::uint32_t bdiv = 4; bdiv <= 254; ++bdiv) {
    std::uint64_t cd = (clock_hz + baud * (bdiv + 1ull) / 2) / (baud * (bdiv + 1ull));
    if (cd < 1 || cd > 65535)
      continue;
    const std::uint64_t actual = clock_hz / (cd * (bdiv + 1));
    const std::uint64_t err = actual > baud ? actual - baud : baud - actual;
    if (err < best_err) {
      best_err = err;
      best = {static_cast<std::uint32_t>(cd), bdiv};
    }
  }
  if (best_err == ~std::uint64_t{0} || best_err * 100 > std::uint64_t{baud} * 3)
    return std::nullopt;
  return best;
}

// Polls of a full transmit FIFO are bounded: a UART that never drains drops characters
// instead of hanging the machine, and counts them. The bound of init's wait too.
inline constexpr unsigned uart_max_polls = 100000;

template <regs::bus B>
class uart {
public:
  explicit uart(B bus) noexcept : r_(bus) {}

  // Both directions off and reset, interrupts off, 8N1, the baud rate, then on, once the
  // reset is over (its two bits clear themselves; Linux's xuartps waits for them too).
  // False (the UART left off) for a rate the divisors cannot reach, and for a reset that
  // does not end within uart_max_polls reads. What the FIFOs held is lost.
  bool init(std::uint64_t clock_hz, std::uint32_t baud) noexcept {
    const auto s = uart_baud(clock_hz, baud);
    if (!s)
      return false;
    namespace u = uart_regs;
    r_.template write<u::cr>(u::rxdis | u::txdis);
    r_.template write<u::idr>(0x3fff);
    r_.template write<u::mr>(u::mode_8n1);
    r_.template write<u::baudgen>(s->cd);
    r_.template write<u::bauddiv>(s->bdiv);
    r_.template write<u::cr>(u::rxrst | u::txrst | u::rxdis | u::txdis);
    for (unsigned i = 0; r_.template read<u::cr>().raw() & (u::rxrst | u::txrst); ++i)
      if (i == uart_max_polls)
        return false;
    r_.template write<u::cr>(u::rxen | u::txen);
    return true;
  }
  // Whether the transmit FIFO takes a character now, and the write for a caller that knows
  // it does: for a writer with a wait of its own (a console's machine::serial_line).
  [[nodiscard]] bool room() noexcept { return !r_.template get<uart_regs::tx_full>(); }
  void send(char byte) noexcept {
    r_.template write<uart_regs::fifo>(static_cast<std::uint8_t>(byte));
  }
  // Whether all that was sent has left the pin.
  [[nodiscard]] bool drained() noexcept {
    const auto status = r_.template read<uart_regs::sr>();
    return status.template get<uart_regs::tx_empty>() != 0 &&
           status.template get<uart_regs::tx_active>() == 0;
  }
  // Waits for room, for each character anew. True if the character went into the FIFO.
  bool put(char c) noexcept {
    for (unsigned i = 0; !room(); ++i)
      if (i == uart_max_polls) {
        ++dropped_;
        return false;
      }
    send(c);
    return true;
  }
  // A received character, or -1 when the receive FIFO is empty.
  int get() noexcept {
    if (r_.template get<uart_regs::rx_empty>())
      return -1;
    return static_cast<int>(r_.template read<uart_regs::fifo>().raw() & 0xff);
  }
  // The receive interrupt: RTRIG with RXWM 1, raised when the receive FIFO's level
  // reaches one character, so no timeout is needed to see a lone byte. The handler is
  // receive(): it clears the status first and drains after.
  void enable_receive_interrupt() noexcept {
    namespace u = uart_regs;
    r_.template write<u::rxwm>(1);
    r_.template write<u::cisr>(u::int_all);
    r_.template write<u::ier>(u::int_rtrig);
  }
  void disable_interrupts() noexcept {
    namespace u = uart_regs;
    r_.template write<u::idr>(u::int_all);
    r_.template write<u::cisr>(u::int_all);
  }
  // Clears the latched status bits; returns them.
  std::uint32_t ack() noexcept {
    const std::uint32_t v = r_.template read<uart_regs::cisr>().raw();
    if (v)
      r_.template write<uart_regs::cisr>(v);
    return v;
  }
  // The receive interrupt's handler: acknowledges, then passes every character in the
  // FIFO to `f(char)` (at most uart_max_polls: a FIFO that never empties cannot hold the
  // caller); returns how many. UG1085 describes RTRIG as an event (the FIFO's level
  // reaching RXWM), latched until cleared. In this order a character that arrives after
  // the drain found the FIFO empty raises RTRIG again; drained first and acknowledged
  // after, that character's event would be cleared with the others and it would wait in
  // the FIFO with nothing pending (P13B-6; Linux's xuartps clears first too). Where
  // RTRIG follows the level (QEMU), the acknowledgement may be latched again at once:
  // one interrupt that finds nothing, no character lost.
  template <class F>
  unsigned receive(F&& f) noexcept {
    (void)ack();
    unsigned n = 0;
    for (int c = get(); c >= 0; c = get()) {
      f(static_cast<char>(c));
      if (++n == uart_max_polls)
        break;
    }
    return n;
  }
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

private:
  regs::block<B> r_;
  std::uint64_t dropped_ = 0;
};

} // namespace vtr::cadence
