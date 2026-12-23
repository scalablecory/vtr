// A register model of the SiFive SPI block, written from the SiFive FU540-C000 Manual v1p4,
// chapter 16 (sections in brackets), with the bus in virtual time and spi::sim::target
// register models on its chip selects.
// - csmode [16.8]: AUTO asserts the chip select for each frame; HOLD from the first frame
//   until csmode or csid is written with another value, csdef changes the selected pin, or
//   the memory-mapped mode is turned on; OFF asserts nothing. A write waits for the frame
//   under way [16.1].
// - A frame moves while txdata's FIFO holds one: cssck periods before the first after the
//   chip select [16.9], then 8. fmt.dir = 1 receives nothing [16.10]. fmt.endian = 1 sends the
//   least significant bit first.
// - txdata and rxdata with their flags [16.11, 16.12]; a write to a full FIFO is ignored.
// - fctrl.en, set after reset where there is a flash interface, stops the FIFOs' frames
//   (assumed: the manual has the two modes exclude each other).
// Assumed, since the manual does not say: FIFOs of 8 frames; a frame leaves the transmit FIFO
// when it starts, so nine can be on their way; one that finds the receive FIFO full is lost; a
// chip select in OFF is at its idle level.
// Not modelled: frames of other sizes, dual and quad, sckcs, interxfr, the interrupts, the
// memory-mapped reads themselves.
//
// violations counts what the block would let pass: a txdata write to a full FIFO, a frame lost
// at a full receive FIFO, a frame with no chip select held (csmode AUTO), a set-up register
// written while frames are on their way, a csid without a pin.
// Faults: stall_next (the next transaction's frames stop after stall_after, for stall_time),
// extra_next (so many frames more than were sent come in at the next transaction's end).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/regs/sim.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sifive::testing {

// The model's virtual time.
struct virtual_time {
  time::instant at{};
  [[nodiscard]] time::instant now() const noexcept { return at; }
};

// See the header comment.
struct spi_model {
  using space = regs::sim_space<12>;
  using target = spi::sim::target;
  static constexpr std::size_t fifo = 8;

  explicit spi_model(std::uint32_t input, std::uint32_t pins = 4, bool has_flash = true)
      : input_hz(input), chip_selects(pins), memory_mapped(has_flash), csdef((1u << pins) - 1u),
        fmt(has_flash ? 0x80008u : 0x80000u) {
    namespace r = spi_regs;
    for (const std::uint32_t offset : {r::sckdiv, r::sckmode, r::csid, r::csdef, r::csmode,
                                       r::delay0, r::delay1, r::fmt, r::txdata, r::rxdata, r::ie})
      registers.add(offset, 4, regs::access::rw, 0, &on_read, &on_write, this);
    if (has_flash)
      registers.add(r::fctrl, 4, regs::access::rw, 1, &on_read, &on_write, this);
  }
  void connect(std::uint32_t pin, target& part) noexcept { targets[pin] = &part; }

  // --- time ---
  [[nodiscard]] time::instant next_due() const noexcept {
    return shifting ? due : stalled ? stalled_until : time::instant::max();
  }
  void advance_to(time::instant until) noexcept {
    while (next_due() <= until) {
      clock.at = next_due();
      if (shifting)
        end_frame();
      else
        stalled = false;
      start_frame();
    }
    if (until > clock.at)
      clock.at = until;
  }

  // --- what a test looks at ---
  [[nodiscard]] std::uint32_t hz() const noexcept { return input_hz / (2 * (sckdiv + 1)); }
  // A pin's level.
  [[nodiscard]] bool line(std::uint32_t pin) const noexcept {
    const bool idle = (csdef >> pin & 1u) != 0;
    return asserted && csid == pin ? !idle : idle;
  }

  space registers;
  virtual_time clock;
  std::uint32_t input_hz, chip_selects;
  bool memory_mapped;
  std::uint32_t sckdiv = 3, sckmode = 0, csid = 0, csdef, csmode = 0;
  std::uint32_t delay0 = 0x10001, delay1 = 1, fmt;
  std::array<target*, spi_max_chip_selects> targets{};
  unsigned violations = 0;
  std::uint64_t frames = 0, transactions = 0;
  std::uint64_t to_nobody = 0; // frames in csmode OFF
  bool stall_next = false;
  std::uint32_t stall_after = 0, extra_next = 0;
  time::duration stall_time = time::milliseconds(3);

private:
  // A FIFO of the block.
  struct queue {
    std::array<std::uint8_t, fifo> bytes{};
    std::size_t head = 0, count = 0;
    void push(std::uint8_t value) noexcept { bytes[(head + count++) % fifo] = value; }
    std::uint8_t pop() noexcept {
      const std::uint8_t value = bytes[head];
      head = (head + 1) % fifo;
      --count;
      return value;
    }
  };

  static std::uint64_t on_read(void* context, space::slot& reg) noexcept {
    auto& m = *static_cast<spi_model*>(context);
    namespace r = spi_regs;
    switch (reg.offset) {
    case r::txdata:
      return m.sending.count == fifo ? r::data_flag : 0u;
    case r::rxdata: {
      if (m.received.count == 0)
        return r::data_flag;
      return m.received.pop();
    }
    default:
      return reg.value;
    }
  }
  static void on_write(void* context, space::slot& reg, std::uint64_t written) noexcept {
    auto& m = *static_cast<spi_model*>(context);
    const auto v = static_cast<std::uint32_t>(written);
    namespace r = spi_regs;
    switch (reg.offset) {
    case r::txdata:
      if (m.sending.count == fifo)
        ++m.violations;
      else
        m.sending.push(static_cast<std::uint8_t>(v));
      m.start_frame();
      return;
    case r::csmode:
      m.csmode_written = v & 3u;
      m.csmode_waits = m.shifting;
      if (!m.shifting)
        m.take_csmode();
      return;
    case r::csdef:
      if (((m.csdef ^ v) >> m.csid & 1u) != 0)
        m.release();
      m.csdef = v & ((1u << m.chip_selects) - 1u);
      return;
    case r::fctrl:
      m.memory_mapped = (v & 1u) != 0;
      if (m.memory_mapped)
        m.release();
      return;
    default:
      m.set_up(reg.offset, v);
      return;
    }
  }
  // A write to a register that no frame on its way may see change.
  void set_up(std::uint32_t offset, std::uint32_t value) noexcept {
    namespace r = spi_regs;
    violations += shifting || sending.count != 0 ? 1u : 0u;
    switch (offset) {
    case r::sckdiv:
      sckdiv = value & 0xfffu;
      return;
    case r::sckmode:
      sckmode = value & 3u;
      return;
    case r::csid:
      if (value != csid)
        release();
      csid = value;
      violations += value >= chip_selects ? 1u : 0u;
      return;
    case r::delay0:
      delay0 = value;
      return;
    case r::delay1:
      delay1 = value;
      return;
    case r::fmt:
      fmt = value;
      return;
    default:
      return;
    }
  }

  void take_csmode() noexcept {
    csmode_waits = false;
    if (csmode_written != csmode)
      release();
    csmode = csmode_written;
  }
  [[nodiscard]] spi::device_config bus_config() const noexcept {
    spi::device_config c{};
    c.chip_select = csid;
    c.mode = static_cast<spi::mode>((sckmode & 1u) | (sckmode & 2u));
    c.order = (fmt & spi_regs::fmt_lsb_first) != 0 ? spi::bit_order::lsb_first
                                                   : spi::bit_order::msb_first;
    c.cs = (csdef >> csid & 1u) != 0 ? spi::cs_polarity::active_low : spi::cs_polarity::active_high;
    c.max_hz = hz();
    return c;
  }
  void assert_pin() noexcept {
    asserted = true;
    ++transactions;
    moved = 0;
    stalling = std::exchange(stall_next, false);
    extra = std::exchange(extra_next, 0u);
    if (targets[csid] != nullptr)
      targets[csid]->select(bus_config(), hz());
  }
  void release() noexcept {
    if (asserted && targets[csid] != nullptr)
      targets[csid]->deselect();
    asserted = false;
  }

  void start_frame() noexcept {
    if (shifting || stalled || memory_mapped || sending.count == 0)
      return;
    std::uint32_t periods = 8;
    if (csmode != spi_regs::csmode_off && !asserted) {
      assert_pin();
      periods += delay0 & 0xffu;
      violations += csmode == spi_regs::csmode_auto ? 1u : 0u;
    }
    if (stalling && moved == stall_after) {
      stalling = false;
      stalled = true;
      stalled_until = clock.at + stall_time;
      return;
    }
    shifting = true;
    under_way = sending.pop();
    due = clock.at + time::nanoseconds(periods * ((1'000'000'000ll + hz() - 1) / hz()));
  }
  void end_frame() noexcept {
    shifting = false;
    ++frames;
    ++moved;
    const spi::device_config c = bus_config();
    const std::uint32_t out = spi::sim::to_wire(under_way, c);
    std::uint32_t in = 0xff;
    if (asserted && targets[csid] != nullptr)
      in = targets[csid]->exchange(out);
    to_nobody += asserted ? 0u : 1u;
    if ((fmt & spi_regs::fmt_tx_only) == 0)
      receive(static_cast<std::uint8_t>(spi::sim::to_wire(in, c)));
    if (sending.count == 0)
      for (; extra > 0; --extra)
        receive(0x5a);
    if (csmode == spi_regs::csmode_auto)
      release();
    if (csmode_waits)
      take_csmode();
  }
  void receive(std::uint8_t value) noexcept {
    if (received.count == fifo)
      ++violations;
    else
      received.push(value);
  }

  queue sending, received;
  std::uint8_t under_way = 0; // the frame that shifts
  bool shifting = false, asserted = false, stalling = false, stalled = false;
  bool csmode_waits = false; // csmode_written takes effect when the frame under way ends
  std::uint32_t csmode_written = 0;
  std::uint32_t moved = 0; // frames since the chip select was asserted
  std::uint32_t extra = 0;
  time::instant due{}, stalled_until{};
};

} // namespace vtr::sifive::testing
