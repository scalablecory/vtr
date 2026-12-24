// The DMA controller (datasheet 12.6) for the driver's tests: 16 channels with alias 0's
// registers and AL1_CTRL, INTR, MULTI_CHAN_TRIGGER and CHAN_ABORT; SRAM at 0x20000000;
// peripheral registers reached through ports (the SPI and PIO models' buses) and paced
// by DREQ functions the test supplies. Not for images.
//
// Time passes in steps: each read of the DMA's registers is one step, and `step(n)`
// runs more. In a step each running channel whose DREQ is asserted (its TREQ_SEL 63:
// always) makes one transfer (a level-sensitive simplification of 12.6.4.2's credits),
// and `on_step` runs (the peripherals' own time). A read or write outside SRAM and the
// ports is a bus error: the channel halts with READ_ERROR or WRITE_ERROR, raises INTR,
// and does not chain (12.6.7.1).
//
// The abort (12.6.8.3) takes `abort_steps` steps; BUSY drops `busy_lead` steps before
// CHAN_ABORT clears (a restart then is ignored and counted as `abort_triggers`). RP2350-E5 is
// modelled: as the abort ends, the channel that last completed a write fires its CHAIN_TO, and a
// trigger in the abort's last step (the channel inactive and enabled) completes with a zero count,
// raising INTR and firing CHAIN_TO, without transferring anything.
//
// Misuse is counted, not obeyed: a channel's registers written while it runs (`live`),
// a trigger of a channel halted on an error (`refused`), unaligned addresses, other
// aliases (`unsupported`).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// The DMA block and the SRAM it copies in: `s.bus()` is the driver's bus.
class dma_model {
public:
  using sp = space<16 * 5 + 4>;
  sp s; // the block's registers
  static constexpr std::uint32_t sram_base = 0x20000000, sram_size = 0x10000;
  std::vector<std::uint8_t> sram = std::vector<std::uint8_t>(sram_size);
  // Peripheral registers at [base, base + size), read and written by the functions.
  struct port {
    std::uint32_t base, size;
    std::function<std::uint32_t(std::uint32_t)> read;        // offset
    std::function<void(std::uint32_t, std::uint32_t)> write; // offset, value
  };
  std::vector<port> ports;
  std::array<std::function<bool()>, 64> dreqs{}; // empty: never asserted (63: always)
  std::function<void()> on_step;
  unsigned abort_steps = 6;
  unsigned busy_lead = 2; // BUSY reads low for the abort's last `busy_lead` steps
  unsigned bandwidth = 0; // transfers a step across all channels (0: no limit)
  unsigned live = 0, refused = 0, unaligned = 0, unsupported = 0, abort_triggers = 0;
  std::array<unsigned, 16> completions{}, triggers{};
  std::uint64_t steps = 0;

  dma_model() {
    namespace r = dma_regs;
    for (unsigned c = 0; c < r::channels; ++c) {
      s.add(r::ch(c, r::read_addr), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
      s.add(r::ch(c, r::write_addr), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
      s.add(r::ch(c, r::trans_count), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
      s.add(r::ch(c, r::ctrl_trig), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
      s.add(r::ch(c, r::al1_ctrl), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    } // CTRL resets to 0: CHAIN_TO 0, so channels 1 and up chain to 0 (Table 1259)
    s.add(r::intr, 4, regs::access::rw, 0, &r_intr, &w_intr, this);
    s.add(r::multi_chan_trigger, 4, regs::access::rw, 0, nullptr, &w_multi, this);
    s.add(r::chan_abort, 4, regs::access::rw, 0, &r_abort, &w_abort, this);
  }
  dma_model(const dma_model&) = delete;
  dma_model& operator=(const dma_model&) = delete;

  void step(unsigned count = 1) {
    for (unsigned i = 0; i < count; ++i)
      step1();
  }
  [[nodiscard]] bool busy(unsigned channel_index) const noexcept { return ch_[channel_index].busy; }
  [[nodiscard]] std::uint32_t intr() const noexcept { return intr_; }
  [[nodiscard]] std::uint32_t write_addr(unsigned channel_index) const noexcept {
    return ch_[channel_index].write;
  }
  // A bus error on the channel's next transfer (as if its address were forbidden).
  void fail_next(unsigned channel_index, bool on_read) noexcept {
    ch_[channel_index].inject = on_read ? 1 : 2;
  }
  std::uint8_t* mem(std::uint32_t addr) noexcept { return &sram[addr - sram_base]; }

private:
  struct channel {
    std::uint32_t read = 0, write = 0, count = 0, reload = 0, ctrl = 0;
    bool busy = false, read_error = false, write_error = false;
    unsigned aborting = 0;
    bool late_trigger = false; // triggered in its abort's last step (RP2350-E5)
    int inject = 0;
  };
  std::array<channel, 16> ch_{};
  std::uint32_t intr_ = 0, abort_ = 0;
  int last_writer_ = -1; // the channel that last completed a write
  unsigned rr_ = 0;      // the low-priority channel served first in the next step

  static dma_model& self(void* c) noexcept { return *static_cast<dma_model*>(c); }

  void trigger(unsigned c) {
    channel& k = ch_[c];
    if (k.aborting == 1 && (k.ctrl & dma_regs::ctrl_en)) {
      k.late_trigger = true; // inactive and enabled on the abort's last cycle
      ++abort_triggers;
      return;
    }
    if (k.aborting) {
      ++abort_triggers; // restarted before CHAN_ABORT cleared: ignored
      return;
    }
    if (!(k.ctrl & dma_regs::ctrl_en) || k.busy || k.aborting)
      return; // 12.6.3: ignored when disabled or running
    if (k.read_error || k.write_error) {
      ++refused;
      return;
    }
    ++triggers[c];
    k.count = k.reload;
    k.busy = true;
    if ((k.count & dma_regs::count_max) == 0)
      complete(c);
  }
  void complete(unsigned c) {
    channel& k = ch_[c];
    ++completions[c];
    if (!(k.ctrl & dma_regs::ctrl_irq_quiet))
      intr_ |= 1u << c;
    const bool self_trigger = (k.reload >> 28) == 1;
    if (self_trigger) {
      k.count = k.reload;
    } else {
      k.busy = false;
    }
    const unsigned to = (k.ctrl >> dma_regs::ctrl_chain_to_shift) & 0xf;
    if (to != c)
      trigger(to);
  }
  bool bus_read(std::uint32_t a, unsigned size, std::uint32_t& v) {
    if (a >= sram_base && a + size <= sram_base + sram_size) {
      v = 0;
      for (unsigned i = 0; i < size; ++i)
        v |= std::uint32_t{sram[a - sram_base + i]} << (8 * i);
      return true;
    }
    for (port& p : ports)
      if (a >= p.base && a < p.base + p.size) {
        v = p.read(a - p.base);
        if (size < 4)
          v &= (1u << (8 * size)) - 1;
        return true;
      }
    return false;
  }
  bool bus_write(std::uint32_t a, unsigned size, std::uint32_t v) {
    if (a >= sram_base && a + size <= sram_base + sram_size) {
      for (unsigned i = 0; i < size; ++i)
        sram[a - sram_base + i] = static_cast<std::uint8_t>(v >> (8 * i));
      return true;
    }
    for (port& p : ports)
      if (a >= p.base && a < p.base + p.size) {
        p.write(a - p.base, v);
        return true;
      }
    return false;
  }
  static std::uint32_t advance(std::uint32_t a, unsigned size, bool incr, unsigned ring_bits) {
    if (!incr)
      return a;
    const std::uint32_t next = a + size;
    if (ring_bits == 0)
      return next;
    const std::uint32_t m = (1u << ring_bits) - 1;
    return (a & ~m) | (next & m);
  }
  void transfer(unsigned c) {
    namespace r = dma_regs;
    channel& k = ch_[c];
    const unsigned size = 1u << ((k.ctrl >> r::ctrl_data_size_shift) & 3);
    if ((k.read % size) || (k.write % size))
      ++unaligned;
    std::uint32_t v = 0;
    if (k.inject == 1 || !bus_read(k.read, size, v)) {
      halt(c, true);
      return;
    }
    if (k.inject == 2 || !bus_write(k.write, size, v)) {
      halt(c, false);
      return;
    }
    last_writer_ = static_cast<int>(c);
    const unsigned ring = (k.ctrl >> r::ctrl_ring_size_shift) & 0xf;
    const bool ring_write = (k.ctrl & r::ctrl_ring_sel) != 0;
    k.read = advance(k.read, size, k.ctrl & r::ctrl_incr_read, ring_write ? 0 : ring);
    k.write = advance(k.write, size, k.ctrl & r::ctrl_incr_write, ring_write ? ring : 0);
    if ((k.count >> 28) != 0xf) {
      const std::uint32_t n = (k.count & r::count_max) - 1;
      k.count = (k.count & ~r::count_max) | n;
      if (n == 0)
        complete(c);
    }
  }
  void halt(unsigned c, bool on_read) {
    channel& k = ch_[c];
    k.inject = 0;
    (on_read ? k.read_error : k.write_error) = true;
    k.busy = false;
    intr_ |= 1u << c;
  }
  void step1() {
    ++steps;
    // HIGH_PRIORITY channels are served first in each round (Table 1259), then the rest
    // in turn, at most `bandwidth` transfers a step (0: no limit).
    unsigned budget = bandwidth == 0 ? ~0u : bandwidth;
    for (unsigned c = 0; c < dma_regs::channels; ++c)
      if ((ch_[c].ctrl & dma_regs::ctrl_high_priority) && budget > 0)
        budget -= serve(c) ? 1 : 0;
    for (unsigned i = 0; i < dma_regs::channels; ++i) {
      const unsigned c = (rr_ + i) % dma_regs::channels;
      if (!(ch_[c].ctrl & dma_regs::ctrl_high_priority) && budget > 0 && serve(c)) {
        --budget;
        if (bandwidth != 0)
          rr_ = (c + 1) % dma_regs::channels;
      }
    }
    if (on_step)
      on_step();
  }
  bool serve(unsigned c) {
    {
      channel& k = ch_[c];
      if (k.aborting) {
        if (--k.aborting <= busy_lead)
          k.busy = false; // BUSY low before CHAN_ABORT clears
        if (k.aborting == 0) {
          abort_ &= ~(1u << c);
          k.busy = false;
          k.count &= ~dma_regs::count_max;
          // RP2350-E5: the last channel to complete a write fires its CHAIN_TO as its
          // abort ends; a trigger in the abort's last step completes with a zero count,
          // raising INTR and firing CHAIN_TO, without a transfer.
          const unsigned to = (k.ctrl >> dma_regs::ctrl_chain_to_shift) & 0xf;
          if (last_writer_ == static_cast<int>(c) && to != c)
            trigger(to);
          if (k.late_trigger) {
            k.late_trigger = false;
            k.busy = true;
            complete(c);
          }
        }
        return false;
      }
      if (!k.busy || !(k.ctrl & dma_regs::ctrl_en))
        return false; // clearing EN pauses (12.6.8.3)
      const unsigned treq = (k.ctrl >> dma_regs::ctrl_treq_sel_shift) & 0x3f;
      const bool req = treq == dreq::permanent || (dreqs[treq] && dreqs[treq]());
      if (!req)
        return false;
      transfer(c);
      return true;
    }
  }

  static unsigned chan_of(std::uint32_t off) noexcept { return off / dma_regs::ch_stride; }
  static std::uint64_t r_ch(void* c, sp::slot& sl) noexcept {
    namespace r = dma_regs;
    auto& m = self(c);
    m.step1();
    const channel& k = m.ch_[chan_of(sl.offset)];
    switch (sl.offset % r::ch_stride) {
    case r::read_addr:
      return k.read;
    case r::write_addr:
      return k.write;
    case r::trans_count:
      return k.count;
    default: {
      std::uint32_t v =
          k.ctrl & ~(r::ctrl_busy | r::ctrl_read_error | r::ctrl_write_error | r::ctrl_ahb_error);
      if (k.busy || k.aborting > m.busy_lead)
        v |= r::ctrl_busy;
      if (k.read_error)
        v |= r::ctrl_read_error | r::ctrl_ahb_error;
      if (k.write_error)
        v |= r::ctrl_write_error | r::ctrl_ahb_error;
      return v;
    }
    }
  }
  static void w_ch(void* c, sp::slot& sl, std::uint64_t written) noexcept {
    namespace r = dma_regs;
    auto& m = self(c);
    const unsigned n = chan_of(sl.offset);
    channel& k = m.ch_[n];
    const std::uint32_t v = static_cast<std::uint32_t>(written);
    const std::uint32_t reg = sl.offset % r::ch_stride;
    const bool ctrl = reg == r::ctrl_trig || reg == r::al1_ctrl;
    // Changing the addresses, count or configuration (not EN, CHAIN_TO or the error
    // clears) of a running channel.
    if (k.busy && !ctrl)
      ++m.live;
    switch (reg) {
    case r::read_addr:
      k.read = v;
      break;
    case r::write_addr:
      k.write = v;
      break;
    case r::trans_count:
      k.reload = v;
      break;
    default: {
      if (v & r::ctrl_read_error)
        k.read_error = false;
      if (v & r::ctrl_write_error)
        k.write_error = false;
      const std::uint32_t keep_mask =
          ~(r::ctrl_busy | r::ctrl_read_error | r::ctrl_write_error | r::ctrl_ahb_error);
      if (k.busy && ((k.ctrl ^ v) & keep_mask & ~(r::ctrl_en | (0xfu << r::ctrl_chain_to_shift))))
        ++m.live;
      k.ctrl = v & keep_mask;
      if (reg == r::ctrl_trig && v != 0)
        m.trigger(n);
    }
    }
  }
  static std::uint64_t r_intr(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.step1();
    return m.intr_;
  }
  static void w_intr(void* c, sp::slot&, std::uint64_t v) noexcept {
    self(c).intr_ &= ~static_cast<std::uint32_t>(v);
  }
  static void w_multi(void* c, sp::slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    for (unsigned i = 0; i < dma_regs::channels; ++i)
      if ((v >> i) & 1u)
        m.trigger(i);
  }
  static std::uint64_t r_abort(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.step1();
    return m.abort_;
  }
  static void w_abort(void* c, sp::slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    for (unsigned i = 0; i < dma_regs::channels; ++i)
      if ((v >> i) & 1u) {
        m.ch_[i].aborting = m.abort_steps;
        m.abort_ |= 1u << i;
      }
  }
};

} // namespace vtr::rp2350::testing
