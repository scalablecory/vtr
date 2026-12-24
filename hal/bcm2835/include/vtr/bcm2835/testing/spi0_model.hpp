// A register model of the BCM2835 SPI0 block, written from the BCM2835 ARM Peripherals
// manual, chapter 10, and its errata, with the bus in virtual time and spi::sim::target
// register models on chip selects 0 and 1. What it reads into the manual:
// - TA set selects the target on CS (its config: the mode from CPOL and CPHA, the
//   polarity from CSPOLn, the rate core / CDIV); TA cleared deselects it.
// - While TA is set a byte shifts whenever the transmit FIFO holds one and the receive
//   FIFO has room (64 bytes each): 8 clocks, then the byte clocked in is queued. MISO
//   with no target reads 0xff.
// - DONE is TA with the transmit FIFO empty and nothing shifting.
// - The interrupt line (irq()) is the level of DONE under INTD and RXR under INTR.
// Violations: a FIFO written full or read empty; CPOL, CPHA, CS or CLK changed while TA is
// set; an odd CDIV (the errata: it must be even).
// Faults: stall_after (the next transaction stops after that many bytes), extra_next
// (the next transaction's receive FIFO gains one byte more than was sent).
// Not for images.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/bcm2835/spi0.hpp>
#include <vtr/bcm2835/testing/bsc_model.hpp> // vclock, byte_fifo
#include <vtr/regs/sim.hpp>
#include <vtr/spi/sim.hpp>

namespace vtr::bcm2835::testing {

// SPI0 with its devices: `s.bus()` is the driver's bus, and connect() puts a device on a
// chip select.
struct spi0_model {
  using space = regs::sim_space<8>;
  using target = spi::sim::target;
  static constexpr std::size_t fifo = 64;
  space s;
  vclock clock;

  explicit spi0_model(std::uint32_t core = 250'000'000) : core_hz(core) {
    namespace r = spi0_regs;
    for (const std::uint32_t off : {r::cs, r::fifo, r::clk, r::dlen, r::ltoh, r::dc})
      s.add(off, 4, regs::access::rw, 0, &on_read, &on_write, this);
  }
  void connect(std::uint32_t line, target& device) noexcept { targets[line] = &device; }

  [[nodiscard]] time::instant next_due() const noexcept {
    return shifting ? due : time::instant::max();
  }
  void advance_to(time::instant until) noexcept {
    while (shifting && due <= until) {
      clock.t = due;
      end_byte();
    }
    if (until > clock.t)
      clock.t = until;
  }
  [[nodiscard]] std::uint32_t hz() const noexcept {
    return core_hz / (cdiv == 0 ? spi0_max_cdiv : cdiv);
  }
  [[nodiscard]] bool asserted(std::uint32_t chip_select) const noexcept {
    return (cs & spi0_regs::cs_ta) != 0 && (cs & 3u) == chip_select;
  }
  // A line's level: its polarity's active level while asserted, the other otherwise.
  [[nodiscard]] bool line(std::uint32_t chip_select) const noexcept {
    const bool high = (cs & (spi0_regs::cs_cspol0 << chip_select)) != 0;
    return asserted(chip_select) ? high : !high;
  }
  [[nodiscard]] bool irq() const noexcept {
    namespace r = spi0_regs;
    const std::uint32_t st = status();
    return ((st & r::cs_intd) != 0 && (st & r::cs_done) != 0) ||
           ((st & r::cs_intr) != 0 && (st & r::cs_rxr) != 0);
  }

  std::uint32_t core_hz;
  std::array<target*, 3> targets{};
  unsigned violations = 0;
  std::uint64_t transactions = 0, bytes = 0;
  std::uint32_t cs = 0, cdiv = 0, clk_writes = 0;
  bool stall_armed = false, extra_next = false;
  std::uint32_t stall_after = 0;
  byte_fifo<fifo> tx, rx;

private:
  static spi0_model& self(void* p) { return *static_cast<spi0_model*>(p); }
  std::uint32_t status() const noexcept {
    namespace r = spi0_regs;
    std::uint32_t v = cs & 0x00e01fffu;
    const bool ta = (cs & r::cs_ta) != 0;
    v |= ta && tx.empty() && !shifting ? r::cs_done : 0u;
    v |= !rx.empty() ? r::cs_rxd : 0u;
    v |= !tx.full() ? r::cs_txd : 0u;
    v |= rx.count >= 48 ? r::cs_rxr : 0u;
    v |= rx.full() ? r::cs_rxf : 0u;
    return v;
  }
  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    auto& m = self(p);
    namespace r = spi0_regs;
    switch (sl.offset) {
    case r::cs:
      return m.status();
    case r::fifo:
      if (m.rx.empty()) {
        ++m.violations;
        return 0;
      }
      {
        const std::uint8_t v = m.rx.pop();
        m.maybe_shift();
        return v;
      }
    case r::clk:
      return m.cdiv;
    default:
      return sl.value;
    }
  }
  static void on_write(void* p, space::slot& sl, std::uint64_t v64) noexcept {
    auto& m = self(p);
    namespace r = spi0_regs;
    const auto v = static_cast<std::uint32_t>(v64);
    switch (sl.offset) {
    case r::cs:
      m.write_cs(v);
      break;
    case r::fifo:
      if (m.tx.full())
        ++m.violations;
      else
        m.tx.push(static_cast<std::uint8_t>(v));
      m.maybe_shift();
      break;
    case r::clk:
      if ((m.cs & r::cs_ta) != 0)
        ++m.violations;
      m.cdiv = v & 0xffffu;
      if ((m.cdiv & 1u) != 0 || v > 0xffffu) // odd, or past the 16-bit field
        ++m.violations;
      ++m.clk_writes;
      break;
    default:
      break;
    }
  }

  void write_cs(std::uint32_t v) noexcept {
    namespace r = spi0_regs;
    const bool was = (cs & r::cs_ta) != 0, now = (v & r::cs_ta) != 0;
    constexpr std::uint32_t shape = 3u | r::cs_cpha | r::cs_cpol;
    if (was && now && ((cs ^ v) & shape) != 0)
      ++violations;
    if ((v & r::cs_clear_tx) != 0)
      tx.clear();
    if ((v & r::cs_clear_rx) != 0)
      rx.clear();
    cs = v & ~(r::cs_clear_tx | r::cs_clear_rx);
    if (!was && now) {
      ++transactions;
      cur = targets[cs & 3u];
      moved = 0;
      stalling = std::exchange(stall_armed, false);
      extra = std::exchange(extra_next, false);
      if (cur != nullptr) {
        spi::device_config c{};
        c.chip_select = cs & 3u;
        c.mode =
            static_cast<spi::mode>(((cs & r::cs_cpol) ? 2u : 0u) | ((cs & r::cs_cpha) ? 1u : 0u));
        c.cs = (cs & (r::cs_cspol0 << (cs & 3u))) != 0 ? spi::cs_polarity::active_high
                                                       : spi::cs_polarity::active_low;
        c.max_hz = hz();
        cur->select(c, hz());
      }
      maybe_shift();
    } else if (was && !now) {
      shifting = false; // TA off mid-byte: the byte is lost
      if (cur != nullptr)
        cur->deselect();
      cur = nullptr;
    }
  }

  void maybe_shift() noexcept {
    if ((cs & spi0_regs::cs_ta) == 0 || shifting || tx.empty() || rx.full())
      return;
    if (stalling && moved == stall_after)
      return;
    shifting = true;
    due = clock.t + time::nanoseconds(8 * ((1'000'000'000ll + hz() - 1) / hz()));
  }
  void end_byte() noexcept {
    shifting = false;
    const std::uint8_t out = tx.pop();
    const std::uint32_t in = cur != nullptr ? cur->exchange(out) : 0xffu;
    rx.push(static_cast<std::uint8_t>(in));
    ++moved;
    ++bytes;
    if (extra && tx.empty() && !rx.full()) {
      extra = false;
      rx.push(0);
    }
    maybe_shift();
  }

  target* cur = nullptr;
  bool shifting = false, stalling = false, extra = false;
  std::uint32_t moved = 0;
  time::instant due{};
};

} // namespace vtr::bcm2835::testing
