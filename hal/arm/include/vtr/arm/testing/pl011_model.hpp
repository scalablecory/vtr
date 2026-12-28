// A PL011 register model written from DDI 0183 (the PrimeCell UART TRM), for the driver's
// host tests and its fuzz target: both FIFOs (32 entries, as r1p5), the receive FIFO's
// per-character flags (FE, PE, BE, OE in DR bits 11:8), FR, the raw and masked interrupt
// status with the FIFO level triggers of IFLS, ICR, the BREAK of LCR_H, loopback.
//
// The line: what the transmitter sends goes to the peer model's receive FIFO (or this
// model's own, in loopback), one character per step(), and only while that FIFO has room,
// as with hardware flow control (RTS/CTS): the model loses nothing unless a test injects
// an overrun. A BREAK set with LCR_H.BRK is sent once the transmit FIFO is empty (the
// UART finishes the characters before it) and arrives as a received character with BE
// set and data 0. Each FR read also steps the line, so a driver polling FR for the
// transmitter to drain sees it drain. Driver mistakes are counted as `misuse`: a write
// to DR with the transmit FIFO full, a read of DR with the receive FIFO empty and the UART
// enabled, a change of LCR_H, IBRD or FBRD while the UART is enabled.
//
// DMA: rx_request() and tx_request() are the single requests DMACR lets out (2.4.3: one for
// each character waiting, one for each free entry), for a model of an engine to look at.
#pragma once

#include <cstdint>
#include <deque>
#include <string_view>
#include <utility>
#include <vtr/arm/pl011.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::arm::testing {

// One UART; `peer` is the far end of its line.
class pl011_model {
public:
  using space = regs::sim_space<24>;
  static constexpr unsigned depth = 32;

  pl011_model() {
    namespace p = pl011;
    s.add<p::dr>(0, &read_dr, &write_dr, this);
    s.add(0x004, 4, regs::access::rw, 0); // RSR/ECR
    s.add<p::fr>(0x90, &read_fr, nullptr, this);
    s.add<p::ibrd>(0, nullptr, &write_divisor, this);
    s.add<p::fbrd>(0, nullptr, &write_divisor, this);
    s.add<p::lcr_h>(0, nullptr, &write_lcr, this);
    s.add<p::cr>(0x300);
    s.add<p::ifls>(0x12);
    s.add<p::imsc>(0);
    s.add<p::ris>(0, &read_ris, nullptr, this);
    s.add<p::mis>(0, &read_mis, nullptr, this);
    s.add<p::icr>(0, nullptr, &write_icr, this);
    s.add<p::dmacr>(0);
  }
  [[nodiscard]] bool rx_request() const noexcept {
    return (reg(0x048) & pl011::dma_rx) != 0 && !rx.empty();
  }
  [[nodiscard]] bool tx_request() const noexcept {
    return (reg(0x048) & pl011::dma_tx) != 0 && enabled() && tx.size() < depth;
  }
  pl011_model(const pl011_model&) = delete;

  space s;
  pl011_model* peer = nullptr; // where the transmitter's line goes (null: nowhere, dropped)
  std::deque<std::uint16_t> rx;
  std::deque<std::uint8_t> tx;
  std::deque<std::uint8_t> wire; // what left the transmitter with no peer
  unsigned misuse = 0, breaks_sent = 0;
  bool break_pending = false;
  bool step_on_fr = true; // false: the line moves only on step() (a test counting FIFO entries)
  // With `shifts`: a character that has left the FIFO is on the line for one step more, and the
  // UART busy (FR.BUSY, 3.3.2). It is in `wire` from its first bit on.
  bool shifts = false, shifting = false;
  std::uint32_t latched = 0; // OE and the error bits, until ICR clears them
  // QEMU's PL011 (hw/char/pl011.c): its receive trigger is 1 whatever IFLS says, RX is
  // raised only when a character arrives into an empty FIFO and stays until ICR clears
  // it or the FIFO is read empty, and there is no receive timeout. A driver that clears
  // RX after draining, or waits for RX while characters sit in the FIFO, stalls on it.
  // A change of LCR_H.FEN empties the receive FIFO, too.
  bool edge_rx = false;
  // With edge_rx: what was typed at QEMU and has not reached the UART. QEMU stops giving
  // characters when the UART is full (one character with the FIFOs off), and begins again
  // only when DR is read, not when FEN empties the FIFO. type() adds to it.
  std::deque<std::uint8_t> host;
  bool host_stopped = false;
  // Characters that arrive just after an FR read found the receive FIFO empty (the moment
  // between a drain's last look and what the driver does next).
  std::deque<std::uint16_t> arrive_on_empty;

  space::bus_type bus() noexcept { return s.bus(); }
  [[nodiscard]] std::uint32_t reg(std::uint32_t off) const noexcept {
    return static_cast<std::uint32_t>(s.peek(off));
  }
  [[nodiscard]] bool enabled() const noexcept { return reg(0x030) & 1u; }
  [[nodiscard]] bool loopback() const noexcept { return reg(0x030) & (1u << 7); }
  [[nodiscard]] pl011_model* target() noexcept { return loopback() ? this : peer; }

  // One character time on the line.
  void step() noexcept {
    pl011_model* to = target();
    shifting = shifts && !tx.empty();
    if (!tx.empty()) {
      if (!to) {
        wire.push_back(tx.front());
        tx.pop_front();
      } else if (to->rx.size() < depth) {
        to->receive(tx.front());
        tx.pop_front();
      }
      return;
    }
    if (break_pending && (!to || to->rx.size() < depth)) {
      if (to)
        to->receive(pl011::dr_be);
      break_pending = false;
      ++breaks_sent;
    }
  }
  // A character arrives from the line (data with its flag bits); a full FIFO overruns: the
  // interrupt is raised, and the next character that finds room carries OE.
  void receive(std::uint16_t character) noexcept {
    if (rx.size() >= depth) {
      latched |= pl011::int_oe;
      lost_before_ = true;
      return;
    }
    if (character & pl011::dr_be)
      latched |= pl011::int_be;
    rx.push_back(character | (std::exchange(lost_before_, false) ? pl011::dr_oe : 0));
    if (edge_rx && rx.size() == 1)
      latched |= pl011::int_rx;
  }
  // Types `text` at QEMU's end of the line (see host).
  void type(std::string_view text) noexcept {
    host.insert(host.end(), text.begin(), text.end());
    feed();
  }

  [[nodiscard]] std::uint32_t raw_status() const noexcept {
    // IFLS: 0 to 4 are an eighth, a quarter, a half, three quarters, seven eighths full.
    static constexpr unsigned levels[8] = {4, 8, 16, 24, 28, 28, 28, 28};
    const std::uint32_t ifls = reg(0x034);
    const unsigned rx_level = levels[(ifls >> 3) & 7], tx_level = levels[ifls & 7];
    std::uint32_t r = latched;
    if (!edge_rx && rx.size() >= rx_level)
      r |= pl011::int_rx;
    if (!edge_rx && !rx.empty())
      r |= pl011::int_rt; // the receive timeout, as if the line had gone quiet
    if (tx.size() <= tx_level)
      r |= pl011::int_tx;
    return r;
  }

private:
  static pl011_model& self(void* c) noexcept { return *static_cast<pl011_model*>(c); }
  static std::uint64_t read_dr(void* c, space::slot&) noexcept {
    auto& m = self(c);
    std::uint16_t v = 0;
    if (!m.rx.empty()) {
      v = m.rx.front();
      m.rx.pop_front();
    } else if (m.enabled()) {
      ++m.misuse;
    }
    if (m.edge_rx && m.rx.empty())
      m.latched &= ~pl011::int_rx;
    m.host_stopped = false;
    m.feed();
    return v;
  }
  // Gives the UART what the host typed, until it is full.
  void feed() noexcept {
    const std::size_t room = (reg(0x02c) & (1u << 4)) != 0 ? depth : 1;
    while (!host_stopped && !host.empty()) {
      receive(host.front());
      host.pop_front();
      host_stopped = rx.size() >= room;
    }
  }
  static void write_dr(void* c, space::slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    if (m.tx.size() >= depth || !m.enabled()) {
      ++m.misuse;
      return;
    }
    m.tx.push_back(static_cast<std::uint8_t>(v));
  }
  static std::uint64_t read_fr(void* c, space::slot&) noexcept {
    auto& m = self(c);
    if (m.step_on_fr)
      m.step();
    std::uint32_t v = 0;
    if (!m.tx.empty() || m.shifting)
      v |= 1u << 3; // BUSY
    if (m.rx.empty())
      v |= 1u << 4;
    if (m.tx.size() >= depth)
      v |= 1u << 5;
    if (m.rx.size() >= depth)
      v |= 1u << 6;
    if (m.tx.empty())
      v |= 1u << 7;
    if (m.rx.empty() && !m.arrive_on_empty.empty()) {
      m.receive(m.arrive_on_empty.front());
      m.arrive_on_empty.pop_front();
    }
    return v;
  }
  static void write_divisor(void* c, space::slot&, std::uint64_t) noexcept {
    if (self(c).enabled())
      ++self(c).misuse;
  }
  static void write_lcr(void* c, space::slot& sl, std::uint64_t v) noexcept {
    auto& m = self(c);
    // Only BRK may change while the UART runs (DDI 0183 3.3.8).
    if (m.enabled() && ((v ^ m.last_lcr_) & ~std::uint64_t{1}))
      ++m.misuse;
    if ((v & 1) && !(m.last_lcr_ & 1))
      m.break_pending = true;
    if (m.edge_rx && ((v ^ m.last_lcr_) & (1u << 4)) != 0)
      m.rx.clear();
    m.last_lcr_ = v;
    sl.value = v;
  }
  static std::uint64_t read_ris(void* c, space::slot&) noexcept { return self(c).raw_status(); }
  static std::uint64_t read_mis(void* c, space::slot&) noexcept {
    return self(c).raw_status() & self(c).reg(0x038);
  }
  static void write_icr(void* c, space::slot&, std::uint64_t v) noexcept {
    self(c).latched &= ~static_cast<std::uint32_t>(v);
  }
  std::uint64_t last_lcr_ = 0;
  bool lost_before_ = false; // an overrun since the last character that was kept
};

} // namespace vtr::arm::testing
