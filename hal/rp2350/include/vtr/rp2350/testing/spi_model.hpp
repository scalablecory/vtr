// A PL022 SSP (datasheet 12.3) in 8-bit Motorola mode, as master with devices on chip
// selects, or as slave clocked by an outside master. Not for images.
//
// Time passes on status reads: each SSPSR read is one `tick`, and a master frame takes
// `frame_ticks` ticks once a word waits in the TX FIFO and the SSP is enabled. With
// `step_on_status` false only the test's own calls of tick() pass time. A finished frame's reply
// goes into the RX FIFO, or is lost with RORRIS set when it is full (the PL022 does not stop the
// master for a full RX FIFO, 12.3.3.5).
//
// Misuse is counted, not obeyed: CR0, CPSR or MS written while SSE is set (`config_live`),
// a write to a full TX FIFO or a read of an empty RX FIFO (`fifo_misuse`), a frame with no
// device selected or two (`unselected`), a chip select changed mid-frame or with words
// still queued (`cs_busy`), and per device a frame in the wrong mode or above its rate.
#pragma once

#include <cstdint>
#include <deque>
#include <vector>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::rp2350::testing {

// A device on a chip select: the bytes it answers with, and what it was sent. Or `part`, a chip's
// own model, which is told the rate that the block runs at.
struct spi_device {
  spi_mode mode = spi_mode::mode0;
  std::uint32_t max_hz = 1'000'000;
  std::deque<std::uint8_t> replies; // MISO for the coming frames; 0xee when empty
  std::vector<std::vector<std::uint8_t>> transactions; // MOSI per selection
  bool selected = false;
  unsigned wrong_mode = 0, too_fast = 0;
  serial_bus::sim::spi_target* part = nullptr; // outlives the model
};

// The SSP with `devices` on its chip selects: `s.bus()` and `resets.bus()` are the driver's
// buses, a model_cs its chip selects.
class spi_model {
public:
  using sp = space<16>;
  sp s; // the block's registers
  std::uint32_t clk_hz = 150'000'000;
  unsigned frame_ticks = 1;
  bool stuck_clock = false;     // the shifter never finishes a frame
  bool lose_next_reply = false; // the next master frame's reply is lost as if overrun
  std::vector<spi_device> devices;
  unsigned config_live = 0, fifo_misuse = 0, unselected = 0, cs_busy = 0, rx_lost = 0;
  // Slave side: what the outside master received when the TX FIFO was empty.
  unsigned underruns = 0;

  explicit spi_model(unsigned n_devices = 0) : devices(n_devices) {
    namespace r = spi_regs;
    s.add(r::cr0, 4, regs::access::rw, 0, nullptr, &w_cfg, this);
    s.add(r::cr1, 4, regs::access::rw, 0, nullptr, &w_cr1, this);
    s.add(r::dr, 4, regs::access::rw, 0, &r_dr, &w_dr, this);
    s.add(r::sr, 4, regs::access::ro, 0, &r_sr, nullptr, this);
    s.add(r::cpsr, 4, regs::access::rw, 0, nullptr, &w_cfg, this);
    s.add(r::imsc, 4, regs::access::rw, 0);
    s.add(r::ris, 4, regs::access::ro, 0, &r_ris, nullptr, this);
    s.add(r::mis, 4, regs::access::ro, 0);
    s.add(r::icr, 4, regs::access::wo, 0, nullptr, &w_icr, this);
    s.add(r::dmacr, 4, regs::access::rw, 0);
    // RESETS (7.5): the block's bit cycled empties the FIFOs and the registers.
    resets.add(resets_regs::reset::offset, 4, regs::access::rw, 0, nullptr, &w_reset, this);
    resets.add(resets_regs::reset_done::offset, 4, regs::access::ro, 0, &r_reset_done, nullptr,
               this);
  }
  spi_model(const spi_model&) = delete;

  sp resets;
  unsigned block_resets = 0;
  static constexpr unsigned reset_bit_n = 19; // SPI1

  // The chip-select lines, as the CS object drives them.
  void select(unsigned device, bool on) {
    if (busy())
      ++cs_busy;
    spi_device& to = devices[device];
    if (on && !to.selected) {
      to.transactions.emplace_back();
      if (to.part != nullptr)
        to.part->select({.chip_select = device, .mode = mode(), .max_hz = rate_hz()});
    }
    if (!on && to.selected && to.part != nullptr)
      to.part->deselect();
    to.selected = on;
  }
  // The outside master clocks one frame (slave mode): returns what the SSP sent.
  std::uint8_t clock_in(std::uint8_t mosi) {
    std::uint8_t miso = 0;
    if (!tx_.empty()) {
      miso = tx_.front();
      tx_.pop_front();
    } else {
      ++underruns;
    }
    push_rx(mosi);
    return miso;
  }

  [[nodiscard]] bool enabled() const noexcept { return reg(spi_regs::cr1) & spi_regs::cr1_sse; }
  [[nodiscard]] bool slave() const noexcept { return reg(spi_regs::cr1) & spi_regs::cr1_ms; }
  [[nodiscard]] std::uint32_t rate_hz() const noexcept {
    const std::uint32_t cps = reg(spi_regs::cpsr) & 0xfe, scr = (reg(spi_regs::cr0) >> 8) & 0xff;
    return cps ? clk_hz / (cps * (scr + 1)) : 0;
  }
  [[nodiscard]] spi_mode mode() const noexcept {
    const std::uint32_t c = reg(spi_regs::cr0);
    return static_cast<spi_mode>(((c & spi_regs::cr0_spo) ? 2 : 0) |
                                 ((c & spi_regs::cr0_sph) ? 1 : 0));
  }
  [[nodiscard]] std::uint64_t status_reads() const noexcept { return sr_reads_; }
  [[nodiscard]] std::size_t tx_size() const noexcept { return tx_.size(); }
  [[nodiscard]] std::size_t rx_size() const noexcept { return rx_.size(); }
  // Whether a frame is on its way, or waits.
  [[nodiscard]] bool busy() const noexcept { return !tx_.empty() || shifting_; }
  bool step_on_status = true;
  // One SSPCLK-scale step of the master: a frame starts by taking the TX FIFO's head into
  // the shifter (freeing its slot) and ends `frame_ticks` ticks later.
  void tick() {
    if (!enabled() || slave() || stuck_clock)
      return;
    if (!shifting_) {
      if (tx_.empty())
        return;
      shifter_ = tx_.front();
      tx_.pop_front();
      shifting_ = true;
      progress_ = 0;
    }
    if (++progress_ < frame_ticks)
      return;
    shifting_ = false;
    progress_ = 0;
    const std::uint8_t mosi = shifter_;
    std::uint8_t miso = 0xff; // nothing drives MISO
    spi_device* d = nullptr;
    unsigned n = 0;
    for (auto& dev : devices)
      if (dev.selected) {
        d = &dev;
        ++n;
      }
    if (n != 1) {
      ++unselected;
    } else {
      if (d->mode != mode())
        ++d->wrong_mode;
      if (rate_hz() > d->max_hz)
        ++d->too_fast;
      d->transactions.back().push_back(mosi);
      if (d->part != nullptr) {
        miso = d->part->exchange(mosi);
      } else if (!d->replies.empty()) {
        miso = d->replies.front();
        d->replies.pop_front();
      } else {
        miso = 0xee;
      }
    }
    if (lose_next_reply) {
      lose_next_reply = false;
      ris_ |= spi_regs::ris_ror;
      return;
    }
    push_rx(miso);
  }

  // The CPU taken away (an interrupt) at status read number `pause_at` for `pause_ticks`
  // ticks, during which the shifter runs on.
  std::uint64_t pause_at = 0;
  unsigned pause_ticks = 0;

private:
  std::deque<std::uint8_t> tx_, rx_;
  std::uint8_t shifter_ = 0;
  bool shifting_ = false;
  unsigned progress_ = 0;
  std::uint64_t sr_reads_ = 0;
  std::uint32_t ris_ = 0;

  [[nodiscard]] std::uint32_t reg(std::uint32_t off) const noexcept {
    return static_cast<std::uint32_t>(s.peek(off));
  }
  void push_rx(std::uint8_t v) {
    if (rx_.size() >= spi_regs::fifo_depth) {
      ris_ |= spi_regs::ris_ror;
      ++rx_lost;
      return;
    }
    rx_.push_back(v);
  }

  static spi_model& self(void* c) noexcept { return *static_cast<spi_model*>(c); }
  static void w_cfg(void* c, sp::slot&, std::uint64_t) noexcept {
    if (self(c).enabled())
      ++self(c).config_live;
  }
  static void w_cr1(void* c, sp::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    // MS may change only with SSE clear (Table 1154): compare with the value before.
    if ((m.cr1_old_ & spi_regs::cr1_sse) && ((m.cr1_old_ ^ sl.value) & spi_regs::cr1_ms))
      ++m.config_live;
    m.cr1_old_ = static_cast<std::uint32_t>(sl.value);
  }
  static void w_dr(void* c, sp::slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    if (m.tx_.size() >= spi_regs::fifo_depth)
      ++m.fifo_misuse;
    else
      m.tx_.push_back(static_cast<std::uint8_t>(v));
  }
  static std::uint64_t r_dr(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (m.rx_.empty()) {
      ++m.fifo_misuse;
      return 0;
    }
    const std::uint8_t v = m.rx_.front();
    m.rx_.pop_front();
    return v;
  }
  static std::uint64_t r_sr(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (++m.sr_reads_ == m.pause_at)
      for (unsigned i = 0; i < m.pause_ticks; ++i)
        m.tick();
    if (m.step_on_status)
      m.tick();
    std::uint32_t v = 0;
    if (m.tx_.empty())
      v |= spi_regs::sr_tfe;
    if (m.tx_.size() < spi_regs::fifo_depth)
      v |= spi_regs::sr_tnf;
    if (!m.rx_.empty())
      v |= spi_regs::sr_rne;
    if (m.rx_.size() >= spi_regs::fifo_depth)
      v |= spi_regs::sr_rff;
    if (m.enabled() && !m.slave() && m.busy())
      v |= spi_regs::sr_bsy;
    return v;
  }
  static std::uint64_t r_ris(void* c, sp::slot&) noexcept { return self(c).ris_; }
  static void w_icr(void* c, sp::slot&, std::uint64_t v) noexcept {
    self(c).ris_ &= ~static_cast<std::uint32_t>(v & (spi_regs::ris_ror | spi_regs::ris_rt));
  }
  std::uint32_t cr1_old_ = 0;

  static void w_reset(void* c, sp::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    if ((sl.value >> reset_bit_n) & 1u) {
      ++m.block_resets;
      m.tx_.clear();
      m.rx_.clear();
      m.shifting_ = false;
      m.progress_ = 0;
      m.ris_ = 0;
      m.cr1_old_ = 0;
      for (std::uint32_t off :
           {spi_regs::cr0, spi_regs::cr1, spi_regs::cpsr, spi_regs::imsc, spi_regs::dmacr})
        m.s.poke(off, 0);
    }
  }
  static std::uint64_t r_reset_done(void* c, sp::slot&) noexcept {
    return ~self(c).resets.peek(resets_regs::reset::offset) & 0x1fffffffu;
  }
};

// The chip selects of a test: each change goes to the model's lines.
struct model_cs {
  spi_model* m;
  [[nodiscard]] unsigned count() const noexcept { return static_cast<unsigned>(m->devices.size()); }
  void select(unsigned device) noexcept { m->select(device, true); }
  void deselect(unsigned device) noexcept { m->select(device, false); }
};

} // namespace vtr::rp2350::testing
