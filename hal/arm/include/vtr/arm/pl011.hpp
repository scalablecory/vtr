// Arm PrimeCell PL011 UART (DDI 0183), over a regs bus: the polled console (transmit only,
// the firmware's baud rate), and the interrupt-driven port pl011_stream.hpp builds a byte
// stream on (both FIFOs, receive and transmit interrupts, line errors, BREAK).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/regs/regs.hpp>

namespace vtr::arm::pl011 {

struct dr : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
// A received character's flags (read side of DR): framing, parity, break, overrun.
inline constexpr std::uint32_t dr_fe = 1u << 8, dr_pe = 1u << 9, dr_be = 1u << 10, dr_oe = 1u << 11;
struct fr : regs::reg<0x018, std::uint32_t, regs::access::ro> {};
using busy = regs::field<fr, 3, 1>;
using rxfe = regs::field<fr, 4, 1>; // receive FIFO empty
using txff = regs::field<fr, 5, 1>; // transmit FIFO full
using txfe = regs::field<fr, 7, 1>; // transmit FIFO empty
struct ibrd : regs::reg<0x024, std::uint32_t, regs::access::rw> {};
struct fbrd : regs::reg<0x028, std::uint32_t, regs::access::rw> {};
struct lcr_h : regs::reg<0x02c, std::uint32_t, regs::access::rw> {};
using brk = regs::field<lcr_h, 0, 1>;
using fen = regs::field<lcr_h, 4, 1>;
using wlen = regs::field<lcr_h, 5, 2>; // 3: eight bits
struct cr : regs::reg<0x030, std::uint32_t, regs::access::rw> {};
using uarten = regs::field<cr, 0, 1>;
using lbe = regs::field<cr, 7, 1>; // loopback: transmit feeds receive
using txe = regs::field<cr, 8, 1>;
using rxe = regs::field<cr, 9, 1>;
struct ifls : regs::reg<0x034, std::uint32_t, regs::access::rw> {};
struct imsc : regs::reg<0x038, std::uint32_t, regs::access::rw> {};
struct ris : regs::reg<0x03c, std::uint32_t, regs::access::ro> {};
struct mis : regs::reg<0x040, std::uint32_t, regs::access::ro> {};
struct icr : regs::reg<0x044, std::uint32_t, regs::access::wo> {};
struct dmacr : regs::reg<0x048, std::uint32_t, regs::access::rw> {};
// DMACR: the receive and the transmit FIFO's requests to a DMA engine.
inline constexpr std::uint32_t dma_rx = 1u << 0, dma_tx = 1u << 1;
// Interrupt bits (IMSC, RIS, MIS, ICR): receive, transmit, receive timeout, and the line
// errors.
inline constexpr std::uint32_t int_rx = 1u << 4, int_tx = 1u << 5, int_rt = 1u << 6,
                               int_fe = 1u << 7, int_pe = 1u << 8, int_be = 1u << 9,
                               int_oe = 1u << 10, int_all = 0x7ff;
inline constexpr std::uint32_t int_receive = int_rx | int_rt | int_fe | int_pe | int_be | int_oe;

// Polls on a full FIFO are bounded: a UART that never drains (absent, or clock-gated)
// drops characters instead of hanging the machine.
inline constexpr unsigned max_polls = 100000;
// Bytes moved in one service() call in each direction, at most: a receiver that never
// empties (a stuck RXFE) cannot hold the caller.
inline constexpr unsigned max_service_bytes = 256;

// The baud rate divisor for `baud` from the UART's reference clock `clock_hz`: clock /
// (16 * baud) as a 16-bit integer part and a 6-bit fraction, rounded to nearest (DDI 0183
// 3.3.6). Nothing for a rate the divisor cannot reach (integer part 0 or past 65535, or
// the fraction past 65535.0) or one more than 3% off (8N1 tolerates about 4% between both
// ends).
struct divisor {
  std::uint32_t integer = 0, fraction = 0;
};
constexpr std::optional<divisor> baud_divisor(std::uint64_t clock_hz, std::uint32_t baud) noexcept {
  if (baud == 0 || clock_hz == 0)
    return std::nullopt;
  // In 1/64ths, rounded: 64 * clock / (16 * baud) = 4 * clock / baud.
  const std::uint64_t d64 = (8 * clock_hz / baud + 1) / 2;
  const std::uint64_t integer = d64 / 64, fraction = d64 % 64;
  if (integer == 0 || integer > 0xffff || (integer == 0xffff && fraction != 0))
    return std::nullopt;
  const std::uint64_t got = 4 * clock_hz / d64; // the rate the divisor gives
  const std::uint64_t off = got > baud ? got - baud : baud - got;
  if (off * 100 > 3ull * baud)
    return std::nullopt;
  return divisor{static_cast<std::uint32_t>(integer), static_cast<std::uint32_t>(fraction)};
}

// What one service() call saw.
struct events {
  unsigned received = 0, sent = 0; // bytes moved
  unsigned breaks = 0;             // BREAK conditions received
  unsigned errors = 0;             // characters with a framing or parity error (dropped)
  unsigned overruns = 0;           // 1 if characters were lost in a full receive FIFO since the
                                   // last call (how many, the UART does not say)
  bool rx_left = false;            // characters left in the receive FIFO with room for them (the
                                   // bound reached): no interrupt may come for them, poll again
};

template <regs::bus B>
class uart {
public:
  explicit uart(B bus) noexcept : r_(bus) {}
  // The console: interrupts masked, UART and transmitter on; the baud rate as the
  // firmware set it.
  void init() noexcept {
    r_.template write<imsc>(0);
    r_.template modify<cr>([](auto& v) { v.template set<uarten>(1).template set<txe>(1); });
  }
  // Whether the transmit FIFO takes a character now, and the write for a caller that knows
  // it does: for a writer with a wait of its own (a console's machine::serial_line).
  [[nodiscard]] bool room() noexcept { return !r_.template get<txff>(); }
  void send(char byte) noexcept { r_.template write<dr>(static_cast<std::uint8_t>(byte)); }
  // Waits for room, for each character anew. True if the character went into the FIFO.
  bool put(char c) noexcept {
    for (unsigned i = 0; !room(); ++i)
      if (i == max_polls) {
        ++dropped_;
        return false;
      }
    send(c);
    return true;
  }
  // Without waiting: the first of the `size` bytes at `text` that the transmit FIFO has
  // room for now (FR.TXFF clear), as they are; returns how many.
  std::size_t put_some(const char* text, std::size_t size) noexcept {
    std::size_t i = 0;
    for (; i < size && !r_.template get<txff>(); ++i)
      r_.template write<dr>(static_cast<std::uint8_t>(text[i]));
    return i;
  }
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }

  // The interrupt-driven port: the UART disabled while it is reprogrammed (DDI 0183
  // 3.3.8), the baud rate from `clock_hz` when it is non-zero (else the firmware's kept),
  // eight data bits, no parity, one stop bit, both FIFOs on with the receive interrupt at
  // half full and the transmit one at an eighth, every interrupt cleared, then the UART
  // on with receiver and transmitter (and with transmit looped back to receive when
  // `loopback`), the receive interrupts unmasked. Characters that wait in a FIFO already on
  // stay there, and raise no interrupt: call service() once after this. The one character
  // held while the FIFOs were off is lost. False, changing nothing, for a baud rate the
  // clock cannot give.
  bool open(std::uint64_t clock_hz, std::uint32_t baud, bool loopback = false) noexcept {
    std::optional<divisor> div;
    if (clock_hz) {
      div = baud_divisor(clock_hz, baud);
      if (!div)
        return false;
    }
    r_.template write<imsc>(0);
    r_.template write<cr>(0);
    for (unsigned i = 0; i < max_polls && r_.template get<busy>(); ++i) {
    }
    if (div) {
      r_.template write<ibrd>(div->integer);
      r_.template write<fbrd>(div->fraction);
    }
    const bool fifos_were_off = !r_.template get<fen>();
    // LCR_H after the divisors: the write that latches them (DDI 0183 3.3.7).
    r_.template write<lcr_h>(regs::value<lcr_h>{}.template set<fen>(1).template set<wlen>(3));
    // QEMU stops taking characters when its receiver is full (one character with the FIFOs
    // off) until DR is read; the change of FEN empties the receiver, and does not count as
    // a read. Without this one, a character typed early would be the last that ever came.
    if (fifos_were_off)
      (void)r_.template read<dr>();
    r_.template write<ifls>(2u << 3); // RXIFLSEL half full, TXIFLSEL an eighth
    r_.template write<icr>(int_all);
    r_.template write<cr>(regs::value<cr>{}
                              .template set<uarten>(1)
                              .template set<txe>(1)
                              .template set<rxe>(1)
                              .template set<lbe>(loopback ? 1 : 0));
    mask_ = int_receive;
    rx_full_ = false;
    open_ = true;
    r_.template write<imsc>(mask_);
    return true;
  }
  // Interrupts masked, loopback off; receiver and transmitter stay on, as the console
  // needs.
  void close() noexcept {
    open_ = false;
    mask_ = 0;
    r_.template write<imsc>(0);
    r_.template write<icr>(int_all);
    r_.template modify<cr>([](auto& v) { v.template set<lbe>(0); });
  }

  // Moves bytes between the FIFOs and the caller: received ones to `in.put(std::uint8_t)`
  // while `in.room()` (without room the rest wait in the FIFO, and the receive interrupts
  // are masked until room_again), a received BREAK to `in.mark_break()` (in its place in
  // the byte order), bytes to send from `out.get(std::uint8_t&)` (false when it has none:
  // the transmit interrupt is then masked until the next send, unless `out.waiting()` says
  // the caller waits for the transmitter to drain). Clears the interrupts it handles
  // before draining: a character arriving after the drain's last look raises them again
  // (QEMU raises RX only on a character into an empty FIFO; cleared after the drain, it
  // would be lost with the character waiting). A character with a framing or parity
  // error is dropped and counted.
  template <class In, class Out>
  events service(In& in, Out& out) noexcept {
    events e;
    const std::uint32_t status = r_.template read<ris>().raw();
    if (status & int_oe)
      ++e.overruns;
    r_.template write<icr>(int_receive & status);
    unsigned i = 0;
    for (; i < max_service_bytes && !r_.template get<rxfe>(); ++i) {
      if (!in.room()) {
        rx_full_ = true;
        break;
      }
      const std::uint32_t v = r_.template read<dr>().raw();
      if (v & dr_be) {
        ++e.breaks;
        in.mark_break();
        continue;
      }
      if (v & (dr_fe | dr_pe)) {
        ++e.errors;
        continue;
      }
      // DR.OE marks the same loss that RIS.OE told of: counted there, and the character is good.
      in.put(static_cast<std::uint8_t>(v));
      ++e.received;
    }
    e.rx_left = i == max_service_bytes && !rx_full_ && !r_.template get<rxfe>();
    e.sent = send(out);
    return e;
  }
  // Fills the transmit FIFO from `out` (as service does) and keeps the transmit interrupt
  // unmasked only while more waits. Starting a transmission goes through here, not
  // through the interrupt: the PL011 raises its transmit interrupt on the FIFO passing
  // through its level, so an interrupt unmasked over an empty FIFO that was never written
  // never fires (DDI 0183 3.4.3). Returns the bytes written. The mask is kept only
  // while the port is open: a mask of 0 (a full receive ring with nothing to send) is a
  // state of the open port, not its closing.
  template <class Out>
  unsigned send(Out& out) noexcept {
    unsigned sent = 0;
    bool more = true;
    for (unsigned i = 0; i < max_service_bytes && !r_.template get<txff>(); ++i) {
      std::uint8_t b = 0;
      if (!out.get(b)) {
        more = out.waiting();
        break;
      }
      r_.template write<dr>(b);
      ++sent;
    }
    const std::uint32_t want = (rx_full_ ? 0 : int_receive) | (more ? int_tx : 0);
    if (open_ && want != mask_) {
      mask_ = want;
      r_.template write<imsc>(mask_);
    }
    return sent;
  }
  // The caller has room for received bytes again (after put refused one). The characters
  // waiting in the FIFO may raise no interrupt when unmasked (QEMU's RX is an edge, cleared
  // by the service that found no room): the caller services the UART after this.
  void room_again() noexcept {
    if (!rx_full_)
      return;
    rx_full_ = false;
    if (open_) {
      mask_ |= int_receive;
      r_.template write<imsc>(mask_);
    }
  }
  // Everything written has left the UART (transmit FIFO empty and the shifter idle).
  [[nodiscard]] bool drained() noexcept {
    return r_.template get<txfe>() && !r_.template get<busy>();
  }
  // Holds the line in BREAK (on) or releases it.
  void set_break(bool on) noexcept {
    r_.template modify<lcr_h>([on](auto& v) { v.template set<brk>(on ? 1 : 0); });
  }

private:
  regs::block<B> r_;
  std::uint64_t dropped_ = 0;
  std::uint32_t mask_ = 0;
  bool open_ = false, rx_full_ = false;
};

} // namespace vtr::arm::pl011
