// A register model of a BCM2835 auxiliary SPI master (SPI1 or SPI2) and the AUX block's
// ENABLES, written from the BCM2835 ARM Peripherals manual, 2.3, and its errata (the
// corrected STAT layout), with the bus in virtual time and spi::sim::target register
// models on CE0 to CE2. What it reads into the manual:
// - With ENABLES' bit and CNTL0.ENABLE set, the oldest transmit entry leaves its FIFO (so
//   four more fit behind it: "at that time the interface will still be busy") and shifts: its width
//   from bits 28:24 (VAR_WIDTH), its bits MSB-aligned at bit 23, one clock a bit at
//   core / (2 * (SPEED + 1)); what came in is queued right-aligned (4 entries each way).
// - The chip select whose CS bit is 0 is asserted at the start of an entry if it was not;
//   it is released after an entry written through IO, kept after one through TXHOLD.
// - BUSY while an entry shifts.
// - The interrupt line (irq(), AUX_IRQ's bit) is the level of the conditions CNTL1 enables:
//   the transmit FIFO empty (7), and nothing queued or shifting (6).
// Violations: a FIFO written full or read empty; a word received into a full receive
// FIFO (the manual does not say the block waits, so the model loses it, as the
// conservative reading Linux's driver also takes); CNTL0 changed while busy; a CS pattern
// that does not select exactly one line; a mode that is not 0 or 2 (CPOL with OUT_RISING,
// or neither with IN_RISING); VAR_WIDTH, MSBF_OUT or MSBF_IN clear; an entry of 0 or more
// than 24 bits; a transfer with the master not enabled in AUX_ENABLES.
// Faults: stall_after (the next transaction stops after that many words), extra_next
// (its receive FIFO gains one more word than was sent).
// Not for images.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/bcm2835/aux_spi.hpp>
#include <vtr/bcm2835/testing/bsc_model.hpp> // vclock
#include <vtr/regs/sim.hpp>
#include <vtr/spi/sim.hpp>

namespace vtr::bcm2835::testing {

// A FIFO of words, each with whether it came through TXHOLD.
template <std::size_t N>
struct word_fifo {
  std::array<std::uint32_t, N> w{};
  std::array<bool, N> hold{};
  std::size_t head = 0, count = 0;
  [[nodiscard]] bool empty() const noexcept { return count == 0; }
  [[nodiscard]] bool full() const noexcept { return count == N; }
  void push(std::uint32_t word, bool holds = false) noexcept {
    w[(head + count) % N] = word;
    hold[(head + count) % N] = holds;
    ++count;
  }
  // Whether the oldest word came through TXHOLD.
  [[nodiscard]] bool front_holds() const noexcept { return hold[head]; }
  std::uint32_t pop() noexcept {
    const std::uint32_t v = w[head];
    head = (head + 1) % N;
    --count;
    return v;
  }
  void clear() noexcept { head = count = 0; }
};

// One master with its devices: `aux.bus()` and `s.bus()` are the driver's buses, and connect()
// puts a device on a chip select.
struct aux_spi_model {
  using space = regs::sim_space<12>;
  using target = spi::sim::target;
  space aux, s;
  vclock clock;

  explicit aux_spi_model(unsigned master = 1, std::uint32_t core = 250'000'000)
      : which(master), core_hz(core) {
    aux.add(0x00, 4, regs::access::ro);                     // AUX_IRQ
    aux.add(aux_spi_regs::enables, 4, regs::access::rw, 1); // the mini UART was on
    namespace r = aux_spi_regs;
    for (std::uint32_t off : {r::cntl0, r::cntl1, r::stat, r::peek})
      s.add(off, 4, regs::access::rw, 0, &on_read, &on_write, this);
    for (std::uint32_t k = 0; k < 4; ++k) {
      s.add(r::io + 4 * k, 4, regs::access::rw, 0, &on_read, &on_write, this);
      s.add(r::txhold + 4 * k, 4, regs::access::rw, 0, &on_read, &on_write, this);
    }
  }
  void connect(std::uint32_t cs, target& device) noexcept { targets[cs] = &device; }

  [[nodiscard]] time::instant next_due() const noexcept {
    return shifting ? due : time::instant::max();
  }
  void advance_to(time::instant until) noexcept {
    while (shifting && due <= until) {
      clock.t = due;
      end_entry();
    }
    if (until > clock.t)
      clock.t = until;
  }
  [[nodiscard]] std::uint32_t hz() const noexcept {
    return core_hz / (2 * ((cntl0 >> aux_spi_regs::speed_shift) + 1));
  }
  [[nodiscard]] bool enabled() const noexcept {
    return (aux.peek(aux_spi_regs::enables) & (which == 2 ? 4u : 2u)) != 0;
  }
  [[nodiscard]] bool irq() const noexcept {
    return ((cntl1 & aux_spi_regs::cntl1_txempty_irq) != 0 && tx.empty()) ||
           ((cntl1 & aux_spi_regs::cntl1_idle_irq) != 0 && tx.empty() && !shifting);
  }

  unsigned which;
  std::uint32_t core_hz;
  std::array<target*, 3> targets{};
  unsigned violations = 0;
  std::uint64_t selects = 0, words = 0;
  std::uint32_t cntl0 = 0, cntl1 = 0;
  bool stall_armed = false, extra_next = false;
  std::uint32_t stall_after = 0;
  word_fifo<aux_spi_fifo> tx, rx;
  int asserted = -1; // the chip select asserted, or -1

private:
  static aux_spi_model& self(void* p) { return *static_cast<aux_spi_model*>(p); }
  std::uint32_t status() const noexcept {
    namespace r = aux_spi_regs;
    std::uint32_t v =
        (static_cast<std::uint32_t>(tx.count) << 24) | (static_cast<std::uint32_t>(rx.count) << 16);
    v |= tx.full() ? r::stat_tx_full : 0u;
    v |= tx.empty() ? r::stat_tx_empty : 0u;
    v |= rx.full() ? r::stat_rx_full : 0u;
    v |= rx.empty() ? r::stat_rx_empty : 0u;
    v |= shifting ? r::stat_busy : 0u;
    return v;
  }
  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    auto& m = self(p);
    namespace r = aux_spi_regs;
    switch (sl.offset) {
    case r::cntl0:
      return m.cntl0;
    case r::cntl1:
      return m.cntl1;
    case r::stat:
      return m.status();
    case r::peek:
      return m.rx.empty() ? 0 : m.rx.w[m.rx.head];
    default:
      if (m.rx.empty()) {
        ++m.violations;
        return 0;
      }
      {
        const std::uint32_t v = m.rx.pop();
        m.maybe_shift();
        return v;
      }
    }
  }
  static void on_write(void* p, space::slot& sl, std::uint64_t v64) noexcept {
    auto& m = self(p);
    namespace r = aux_spi_regs;
    const auto v = static_cast<std::uint32_t>(v64);
    switch (sl.offset) {
    case r::cntl0:
      if (m.shifting)
        ++m.violations;
      if ((v & r::cntl0_enable) != 0 && (m.cntl0 & r::cntl0_enable) == 0)
        m.arm_faults(); // a transaction begins
      m.cntl0 = v & ~r::cntl0_clearfifo;
      if ((v & r::cntl0_clearfifo) != 0) {
        m.tx.clear();
        m.rx.clear();
      }
      if ((v & r::cntl0_enable) == 0 && m.asserted >= 0)
        m.release();
      m.maybe_shift();
      break;
    case r::cntl1:
      m.cntl1 = v;
      break;
    case r::stat:
    case r::peek:
      ++m.violations;
      break;
    default:
      if (m.tx.full()) {
        ++m.violations;
        break;
      }
      m.tx.push(v, sl.offset >= r::txhold);
      m.maybe_shift();
      break;
    }
  }

  void release() noexcept {
    if (asserted >= 0 && targets[static_cast<std::size_t>(asserted)] != nullptr)
      targets[static_cast<std::size_t>(asserted)]->deselect();
    asserted = -1;
  }
  int selected_line() noexcept {
    const std::uint32_t pattern = (cntl0 >> aux_spi_regs::cs_shift) & 7u;
    for (int i = 0; i < 3; ++i)
      if (pattern == (7u & ~(1u << i)))
        return i;
    return -1;
  }
  void maybe_shift() noexcept {
    namespace r = aux_spi_regs;
    if (shifting || tx.empty() || (cntl0 & r::cntl0_enable) == 0)
      return;
    if (stalling && moved == stall_after)
      return;
    if (!enabled())
      ++violations;
    const int line = selected_line();
    const bool cpol = (cntl0 & r::cntl0_cpol) != 0, out_r = (cntl0 & r::cntl0_out_rising) != 0,
               in_r = (cntl0 & r::cntl0_in_rising) != 0;
    if (line < 0 || !((cpol && out_r && !in_r) || (!cpol && in_r && !out_r)) ||
        (cntl0 & r::cntl0_var_width) == 0 || (cntl0 & r::cntl0_msbf_out) == 0 ||
        (cntl1 & r::cntl1_msbf_in) == 0)
      ++violations;
    entry_holds = tx.front_holds();
    entry = tx.pop();
    entry_bits = (entry >> r::width_shift) & 31u;
    if (entry_bits == 0 || entry_bits > 24)
      ++violations;
    if (asserted < 0 && line >= 0) {
      asserted = line;
      ++selects;
      if (targets[static_cast<std::size_t>(line)] != nullptr) {
        spi::device_config c{};
        c.chip_select = static_cast<std::uint32_t>(line);
        c.mode = cpol ? spi::mode::mode2 : spi::mode::mode0;
        c.word_bits = static_cast<std::uint8_t>(entry_bits);
        c.max_hz = hz();
        targets[static_cast<std::size_t>(line)]->select(c, hz());
      }
    }
    shifting = true;
    due = clock.t + time::nanoseconds(static_cast<std::int64_t>(entry_bits) *
                                      ((1'000'000'000ll + hz() - 1) / hz()));
  }
  void end_entry() noexcept {
    shifting = false;
    const std::uint32_t bits = entry_bits == 0 || entry_bits > 24 ? 8 : entry_bits;
    const std::uint32_t mask = (1u << bits) - 1u;
    const std::uint32_t out = (entry >> (24u - bits)) & mask;
    target* t = asserted >= 0 ? targets[static_cast<std::size_t>(asserted)] : nullptr;
    const std::uint32_t in = t != nullptr ? t->exchange(out) & mask : mask;
    if (rx.full())
      ++violations; // the manual does not say the block waits for room: the word is lost
    else
      rx.push(in);
    ++moved;
    ++words;
    if (extra && tx.empty() && !rx.full()) {
      extra = false;
      rx.push(0);
    }
    if (!entry_holds)
      release();
    maybe_shift();
  }

  // Per transaction: the stall and the extra word arm when the master is enabled.
  void arm_faults() noexcept {
    moved = 0;
    stalling = std::exchange(stall_armed, false);
    extra = std::exchange(extra_next, false);
  }

private:
  bool shifting = false, stalling = false, extra = false;
  bool entry_holds = false; // the entry shifting came through TXHOLD
  std::uint32_t entry = 0, entry_bits = 0, moved = 0;
  time::instant due{};
};

} // namespace vtr::bcm2835::testing
