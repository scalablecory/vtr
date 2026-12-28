// The bodies of dma_model.hpp's functions. Their declarations and contracts are in
// `../dma_model.hpp`, which includes this file at its end; included first, it includes
// dma_model.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/rp2350/testing/dma_model.hpp> // IWYU pragma: keep

namespace vtr::rp2350::testing {

inline dma_model::dma_model() {
  namespace r = dma_regs;
  for (unsigned c = 0; c < r::channels; ++c) {
    s.add(r::ch(c, r::read_addr), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    s.add(r::ch(c, r::write_addr), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    s.add(r::ch(c, r::trans_count), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    s.add(r::ch(c, r::ctrl_trig), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    s.add(r::ch(c, r::al1_ctrl), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    s.add(r::ch(c, r::al3_trans_count), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
    s.add(r::ch(c, r::al3_read_addr_trig), 4, regs::access::rw, 0, &r_ch, &w_ch, this);
  } // CTRL resets to 0: CHAIN_TO 0, so channels 1 and up chain to 0 (Table 1259)
  s.add(r::intr, 4, regs::access::rw, 0, &r_intr, &w_intr, this);
  s.add(r::inte0, 4, regs::access::rw, 0);
  s.add(r::ints0, 4, regs::access::rw, 0, &r_ints, &w_intr, this);
  // The block's own registers, which a channel can write too.
  ports.push_back(
      {rp2350::base::dma, 0x1000,
       [this](std::uint32_t at) { return s.bus().read<std::uint32_t>(at); },
       [this](std::uint32_t at, std::uint32_t v) { s.bus().write<std::uint32_t>(at, v); }});
  s.add(r::multi_chan_trigger, 4, regs::access::rw, 0, nullptr, &w_multi, this);
  s.add(r::chan_abort, 4, regs::access::rw, 0, &r_abort, &w_abort, this);
}

inline std::uint32_t dma_model::address_of(const void* memory, std::size_t size) {
  const auto* const bytes = static_cast<const std::uint8_t*>(memory);
  for (const window& w : windows_)
    if (w.bytes == bytes && size <= w.size)
      return w.base;
  const std::uint32_t after =
      windows_.empty() ? window_base : windows_.back().base + windows_.back().size;
  const auto odd = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(bytes) % 4);
  windows_.push_back({bytes, (after + 7) / 4 * 4 + odd, static_cast<std::uint32_t>(size)});
  return windows_.back().base;
}

inline bool dma_model::active() const noexcept {
  for (const channel& k : ch_)
    if (k.busy || k.aborting != 0)
      return true;
  return false;
}

inline void dma_model::reset() noexcept {
  for (std::uint32_t c = 0; c < dma_regs::channels; ++c)
    for (std::uint32_t at = 0; at < dma_regs::ch_stride; at += 4)
      s.poke(dma_regs::ch(c, at), 0);
  s.poke(dma_regs::inte0, 0);
  ch_ = {};
  intr_ = abort_ = 0;
  last_writer_ = -1;
  rr_ = 0;
}

inline void dma_model::trigger(unsigned c) {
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
  k.starting = start_steps;
  if ((k.count & dma_regs::count_max) == 0)
    complete(c);
}

inline void dma_model::complete(unsigned c) {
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

inline bool dma_model::bus_read(std::uint32_t a, unsigned size, std::uint32_t& v) {
  if (a >= sram_base && a + size <= sram_base + sram_size) {
    v = 0;
    for (unsigned i = 0; i < size; ++i)
      v |= std::uint32_t{sram[a - sram_base + i]} << (8 * i);
    return true;
  }
  for (const window& w : windows_)
    if (a >= w.base && a + size <= w.base + w.size) {
      v = 0;
      for (unsigned i = 0; i < size; ++i)
        v |= std::uint32_t{w.bytes[a - w.base + i]} << (8 * i);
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

inline bool dma_model::bus_write(std::uint32_t a, unsigned size, std::uint32_t v) {
  if (a >= sram_base && a + size <= sram_base + sram_size) {
    for (unsigned i = 0; i < size; ++i)
      sram[a - sram_base + i] = static_cast<std::uint8_t>(v >> (8 * i));
    return true;
  }
  for (port& p : ports)
    if (a >= p.base && a < p.base + p.size) {
      // A narrow write is seen in every lane of the register (2.1.5).
      p.write(a - p.base, size == 1   ? (v & 0xff) * 0x01010101u
                          : size == 2 ? (v & 0xffff) * 0x00010001u
                                      : v);
      return true;
    }
  return false;
}

inline std::uint32_t dma_model::advance(std::uint32_t a, unsigned size, bool incr,
                                        unsigned ring_bits) {
  if (!incr)
    return a;
  const std::uint32_t next = a + size;
  if (ring_bits == 0)
    return next;
  const std::uint32_t m = (1u << ring_bits) - 1;
  return (a & ~m) | (next & m);
}

inline void dma_model::transfer(unsigned c) {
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

inline void dma_model::halt(unsigned c, bool on_read) {
  channel& k = ch_[c];
  k.inject = 0;
  (on_read ? k.read_error : k.write_error) = true;
  k.busy = false;
  intr_ |= 1u << c;
}

inline void dma_model::step1() {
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

inline bool dma_model::serve(unsigned c) {
  channel& k = ch_[c];
  if (k.aborting) {
    if (--k.aborting <= busy_lead)
      k.busy = false; // BUSY low before CHAN_ABORT clears
    if (k.aborting == 0)
      end_abort(c);
    return false;
  }
  if (!k.busy || !(k.ctrl & dma_regs::ctrl_en))
    return false; // clearing EN pauses (12.6.8.3)
  if (k.starting != 0) {
    --k.starting;
    return false;
  }
  const unsigned treq = (k.ctrl >> dma_regs::ctrl_treq_sel_shift) & 0x3f;
  const bool req = treq == dreq::permanent || (dreqs[treq] && dreqs[treq]());
  if (!req)
    return false;
  transfer(c);
  return true;
}

// RP2350-E5: the last channel to complete a write fires its CHAIN_TO as its abort ends; a
// trigger in the abort's last step completes with a zero count, raising INTR and firing
// CHAIN_TO, without a transfer.
inline void dma_model::end_abort(unsigned c) {
  channel& k = ch_[c];
  abort_ &= ~(1u << c);
  k.busy = false;
  k.count &= ~dma_regs::count_max;
  const unsigned to = (k.ctrl >> dma_regs::ctrl_chain_to_shift) & 0xf;
  if (last_writer_ == static_cast<int>(c) && to != c)
    trigger(to);
  if (k.late_trigger) {
    k.late_trigger = false;
    k.busy = true;
    complete(c);
  }
}

inline std::uint64_t dma_model::r_ch(void* c, sp::slot& sl) noexcept {
  namespace r = dma_regs;
  auto& m = self(c);
  m.step1();
  const channel& k = m.ch_[chan_of(sl.offset)];
  switch (sl.offset % r::ch_stride) {
  case r::read_addr:
  case r::al3_read_addr_trig:
    return k.read;
  case r::write_addr:
    return k.write;
  case r::trans_count:
  case r::al3_trans_count:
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

inline void dma_model::w_ch(void* c, sp::slot& sl, std::uint64_t written) noexcept {
  namespace r = dma_regs;
  auto& m = self(c);
  const unsigned index = chan_of(sl.offset);
  channel& k = m.ch_[index];
  const auto v = static_cast<std::uint32_t>(written);
  const std::uint32_t reg = sl.offset % r::ch_stride;
  if (reg == r::ctrl_trig || reg == r::al1_ctrl) {
    m.write_ctrl(index, v, reg == r::ctrl_trig);
    return;
  }
  // The addresses or the count of a running channel.
  if (k.busy)
    ++m.live;
  switch (reg) {
  case r::read_addr:
    k.read = v;
    k.told = true;
    break;
  case r::al3_read_addr_trig:
    k.read = v;
    if (v != 0) // a null trigger starts nothing (12.6.3.1)
      m.trigger(index);
    break;
  case r::write_addr:
    k.write = v;
    break;
  default: // the count, by either name
    k.reload = v;
  }
}

inline void dma_model::write_ctrl(unsigned c, std::uint32_t v, bool triggers_it) {
  namespace r = dma_regs;
  channel& k = ch_[c];
  if (v & r::ctrl_read_error)
    k.read_error = false;
  if (v & r::ctrl_write_error)
    k.write_error = false;
  const std::uint32_t keep_mask =
      ~(r::ctrl_busy | r::ctrl_read_error | r::ctrl_write_error | r::ctrl_ahb_error);
  // EN and CHAIN_TO may change while a channel runs; the rest of its configuration may not.
  if (k.busy && ((k.ctrl ^ v) & keep_mask & ~(r::ctrl_en | (0xfu << r::ctrl_chain_to_shift))))
    ++live;
  k.ctrl = v & keep_mask;
#if defined(VTR_BARRIER_TRACE)
  if (k.told && (v & r::ctrl_en) != 0) {
    k.told = false;
    unordered += order_.ordered() ? 0 : 1;
  }
#endif
  if (triggers_it && v != 0)
    trigger(c);
}

inline std::uint64_t dma_model::r_intr(void* c, sp::slot&) noexcept {
  auto& m = self(c);
  m.step1();
  return m.intr_;
}

inline void dma_model::w_intr(void* c, sp::slot&, std::uint64_t v) noexcept {
  self(c).intr_ &= ~static_cast<std::uint32_t>(v);
}

inline void dma_model::w_multi(void* c, sp::slot&, std::uint64_t v) noexcept {
  auto& m = self(c);
  for (unsigned i = 0; i < dma_regs::channels; ++i)
    if ((v >> i) & 1u)
      m.trigger(i);
}

inline std::uint64_t dma_model::r_abort(void* c, sp::slot&) noexcept {
  auto& m = self(c);
  m.step1();
  return m.abort_;
}

inline void dma_model::w_abort(void* c, sp::slot&, std::uint64_t v) noexcept {
  auto& m = self(c);
  for (unsigned i = 0; i < dma_regs::channels; ++i)
    if ((v >> i) & 1u) {
      m.abort_enabled += (m.ch_[i].ctrl & dma_regs::ctrl_en) != 0 ? 1 : 0;
      if (m.ch_[i].busy)
        m.ch_[i].read += m.read_ahead << ((m.ch_[i].ctrl >> dma_regs::ctrl_data_size_shift) & 3);
      m.ch_[i].aborting = m.abort_steps;
      m.abort_ |= 1u << i;
    }
}

} // namespace vtr::rp2350::testing
