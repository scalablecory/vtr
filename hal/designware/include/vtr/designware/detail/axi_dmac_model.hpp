// The bodies of testing/axi_dmac_model.hpp's register model: register access and the
// channels' moves. The behaviour they model is that header's comment. Included only by it.
#pragma once

namespace vtr::designware::testing {

inline dma_request axi_dmac_model::req(const channel& c) noexcept {
  const std::uint32_t tt = c.cfg_h & axi_regs::cfg_h_tt_fc_mask;
  if (tt == 0)
    return dma_request::burst;
  const unsigned hs = tt == 1 ? (c.cfg_l >> axi_regs::cfg_dst_per_shift) & axi_regs::cfg_per_mask
                              : (c.cfg_l >> axi_regs::cfg_src_per_shift) & axi_regs::cfg_per_mask;
  return port_->request(hs);
}

inline bool axi_dmac_model::can_act(unsigned i) noexcept {
  channel& c = ch_[i];
  if (!c.enabled || fault[i].stall || c.at == step::held)
    return false;
  if (c.at != step::move)
    return true;
  const dma_request r = req(c);
  const std::uint32_t left = c.block_ts + 1 - c.done;
  return left >= msize(c) ? r == dma_request::burst : r != dma_request::none;
}

inline time::instant axi_dmac_model::next_due() noexcept {
  time::instant next = time::instant::max();
  for (unsigned i = 0; i < channel_count; ++i)
    if (can_act(i)) {
      const time::instant t = ch_[i].ready > clock.at ? ch_[i].ready : clock.at;
      if (t < next)
        next = t;
    }
  return next;
}

inline void axi_dmac_model::advance_to(time::instant until) noexcept {
  for (int guard = 0; guard < 1'000'000; ++guard) {
    const time::instant t = next_due();
    if (t > until)
      break;
    clock.at = t;
    for (unsigned i = 0; i < channel_count; ++i)
      if (can_act(i) && ch_[i].ready <= clock.at)
        act(i);
  }
  if (until > clock.at)
    clock.at = until;
}

inline bool axi_dmac_model::irq() const noexcept {
  if (gone || (cfg_ & axi_regs::cfg_int_en) == 0 || (cfg_ & axi_regs::cfg_dmac_en) == 0)
    return false;
  for (const channel& c : ch_)
    if ((c.intstatus & c.signal_ena) != 0)
      return true;
  return false;
}

inline void axi_dmac_model::raise(channel& c, std::uint32_t bits) noexcept {
  c.intstatus |= bits & c.status_ena;
}

inline void axi_dmac_model::fail(channel& c, std::uint32_t bit) noexcept {
  raise(c, bit);
  c.enabled = false;
}

inline void axi_dmac_model::act(unsigned i) noexcept {
  channel& c = ch_[i];
  c.ready = clock.at + beat + fault[i].lag;
  ++transactions;
  switch (c.at) {
  case step::fetch:
    fetch(c);
    break;
  case step::move:
    move(i);
    break;
  case step::writeback:
    writeback(c);
    break;
  case step::held: // can_act keeps a held channel out
    break;
  }
}

// The item at LLP: its words read through the port, LLI_VALID required.
inline void axi_dmac_model::fetch(channel& c) noexcept {
  const std::uint64_t at = llp(c);
  std::array<std::uint32_t, 10> w{};
  for (unsigned k = 0; k < w.size(); ++k)
    if (!port_->read(at + 4 * k, 4, w[k]))
      return fail(c, 1u << 9); // LLI_RD_DEC_ERR
  ++fetches;
  if ((w[9] & axi_regs::ctl_h_lli_valid) == 0)
    return fail(c, axi_regs::int_lli_invalid);
  c.item = at;
  c.sar = std::uint64_t{w[1]} << 32 | w[0];
  c.dar = std::uint64_t{w[3]} << 32 | w[2];
  c.block_ts = w[4];
  c.llp_l = w[6];
  c.llp_h = w[7];
  c.ctl_l = w[8];
  c.ctl_h = w[9];
  c.done = 0;
  c.at = step::move;
}

inline void axi_dmac_model::move(unsigned i) noexcept {
  channel& c = ch_[i];
  const std::uint32_t w = width(c);
  const std::uint32_t left = c.block_ts + 1 - c.done;
  const std::uint32_t burst = left >= msize(c) && req(c) == dma_request::burst ? msize(c) : 1u;
  for (std::uint32_t k = 0; k < burst; ++k) {
    std::uint32_t v = 0;
    if (!port_->read(c.sar, w, v))
      return fail(c, 1u << 5); // SRC_DEC_ERR
    if (!port_->write(c.dar, w, v))
      return fail(c, 1u << 6); // DST_DEC_ERR
    if ((c.ctl_l & axi_regs::ctl_src_fixed) == 0)
      c.sar += w;
    if ((c.ctl_l & axi_regs::ctl_dst_fixed) == 0)
      c.dar += w;
    ++c.done;
    ++c.moved;
    ++items_moved;
    if (c.error_now >= 0 && c.moved == static_cast<std::uint64_t>(c.error_now)) {
      c.error_now = -1;
      return fail(c, fault[i].error_bit);
    }
  }
  if (c.done == c.block_ts + 1)
    c.at = step::writeback;
}

// CTL's high word with LLI_VALID clear and the status word back into the item; then the
// next item, or the end.
inline void axi_dmac_model::writeback(channel& c) noexcept {
  if (!no_writeback && (!port_->write(c.item + 36, 4, c.ctl_h & ~axi_regs::ctl_h_lli_valid) ||
                        !port_->write(c.item + 48, 4, c.done)))
    return fail(c, 1u << 10); // LLI_WR_DEC_ERR
  raise(c, axi_regs::int_block_tfr);
  if ((c.ctl_h & axi_regs::ctl_h_lli_last) != 0) {
    raise(c, axi_regs::int_dma_tfr);
    if (fault[static_cast<std::size_t>(&c - ch_.data())].hold_enable)
      c.at = step::held; // DMA_TFR with CH_EN still set, until a disable
    else
      c.enabled = false;
    return;
  }
  c.at = step::fetch;
}

inline void axi_dmac_model::reset_all() noexcept {
  for (channel& c : ch_)
    c = channel{};
  cfg_ = 0;
}

inline std::uint32_t axi_dmac_model::read(std::uint32_t off) noexcept {
  using namespace axi_regs;
  if (gone)
    return 0xffff'ffffu;
  if (off >= channel_base && off < channel_base + channel_stride * channel_count)
    return read_channel((off - channel_base) / channel_stride,
                        (off - channel_base) % channel_stride);
  switch (off) {
  case axi_regs::id:
  case 0x004:
  case 0x00c:
  case 0x014:
  case common_intstatus_ena:
  case common_intsignal_ena:
  case common_intstatus:
    return 0;
  case compver:
    return compver_value;
  case axi_regs::cfg:
    return cfg_;
  case chen_l: {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < channel_count; ++i)
      v |= ch_[i].enabled ? 1u << i : 0u;
    return v;
  }
  case chen_h:
    return 0;
  case intstatus: {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < channel_count; ++i)
      v |= ch_[i].intstatus != 0 ? 1u << i : 0u;
    return v;
  }
  case axi_regs::reset:
    return reset_;
  default:
    ++unknown;
    return 0;
  }
}

inline std::uint32_t axi_dmac_model::read_channel(unsigned i, std::uint32_t reg) noexcept {
  using namespace axi_regs;
  const channel& chan = ch_[i];
  switch (reg) {
  case sar:
    return static_cast<std::uint32_t>(chan.sar);
  case sar + 4:
    return static_cast<std::uint32_t>(chan.sar >> 32);
  case dar:
    return static_cast<std::uint32_t>(chan.dar);
  case dar + 4:
    return static_cast<std::uint32_t>(chan.dar >> 32);
  case axi_regs::block_ts:
    return chan.block_ts;
  case ctl_l:
    return chan.ctl_l;
  case ctl_h:
    return chan.ctl_h;
  case cfg_l:
    return chan.cfg_l;
  case cfg_h:
    return chan.cfg_h;
  case llp_l:
    return chan.llp_l;
  case llp_h:
    return chan.llp_h;
  case status:
    return chan.at == step::move || chan.at == step::writeback ? chan.done : 0u;
  case status + 4:
    return 0;
  case intstatus_ena:
    return chan.status_ena;
  case ch_intstatus:
    return chan.intstatus;
  case intsignal_ena:
    return chan.signal_ena;
  default:
    ++unknown;
    return 0;
  }
}

inline void axi_dmac_model::write(std::uint32_t off, std::uint32_t value) noexcept {
  using namespace axi_regs;
  if (gone)
    return;
  if (off >= channel_base && off < channel_base + channel_stride * channel_count)
    return write_channel((off - channel_base) / channel_stride,
                         (off - channel_base) % channel_stride, value);
  switch (off) {
  case axi_regs::cfg:
    cfg_ = value & (cfg_dmac_en | cfg_int_en);
    break;
  case chen_l:
    write_chen(value, false);
    break;
  case chen_h:
    write_chen(value, true);
    break;
  case axi_regs::reset:
    if ((value & reset_rst) != 0) {
      for (const channel& c : ch_)
        busy_reset += c.enabled ? 1u : 0u;
      reset_all();
      reset_ = reset_stuck ? reset_rst : 0u;
    }
    break;
  case common_intclear:
  case common_intstatus_ena:
  case common_intsignal_ena:
    break;
  default:
    ++unknown;
    break;
  }
}

inline void axi_dmac_model::write_chen(std::uint32_t value, bool high) noexcept {
  using namespace axi_regs;
  bool any = false;
  for (unsigned i = 0; i < channel_count; ++i) {
    if ((value & (1u << (i + chen_we_shift))) == 0)
      continue;
    any = true;
    channel& c = ch_[i];
    const bool bit = (value & (1u << i)) != 0;
    if (high) { // CH_ABORT
      if (bit && c.enabled && !fault[i].ignore_abort) {
        c.enabled = false;
        raise(c, int_aborted);
      }
      continue;
    }
    if (bit && !c.enabled) {
      enable(i);
    } else if (!bit && c.enabled && !fault[i].ignore_disable) {
      c.enabled = false;
      raise(c, int_disabled);
    }
  }
  if (!any)
    ++no_we;
}

// CH_EN set: the barrier checked, then the channel starts at its first fetch.
inline void axi_dmac_model::enable(unsigned i) noexcept {
  using namespace axi_regs;
#if defined(VTR_BARRIER_TRACE)
  if (!order_.ordered())
    ++unordered;
#endif
  if ((cfg_ & cfg_dmac_en) == 0) {
    ++dmac_off;
    return;
  }
  channel& c = ch_[i];
  if ((c.llp_l & 63u) != 0)
    ++misaligned;
  c.enabled = true;
  c.at = step::fetch;
  c.ready = clock.at;
  c.moved = 0;
  c.error_now = fault[i].error_after;
  fault[i].error_after = -1;
  ++enables[i];
  const std::uint32_t types = (c.cfg_l >> cfg_src_multblk_shift) & 3u;
  const std::uint32_t typed = (c.cfg_l >> cfg_dst_multblk_shift) & 3u;
  if (types != cfg_multblk_ll || typed != cfg_multblk_ll)
    fail(c, 1u << 14); // MULTIBLKTYPE_ERR
}

inline void axi_dmac_model::write_channel(unsigned i, std::uint32_t reg,
                                          std::uint32_t value) noexcept {
  using namespace axi_regs;
  channel& chan = ch_[i];
  const bool status_reg = reg == intstatus_ena || reg == intsignal_ena || reg == intclear;
  if (chan.enabled && !status_reg) {
    ++config_live;
    raise(chan, 1u << 19); // SLVIF_WRONCHEN_ERR
    return;
  }
  switch (reg) {
  case cfg_l:
    chan.cfg_l = value;
    break;
  case cfg_h:
    chan.cfg_h = value;
    break;
  case llp_l:
    chan.llp_l = value;
    break;
  case llp_h:
    chan.llp_h = value;
    break;
  case intstatus_ena:
    chan.status_ena = value;
    chan.intstatus &= value;
    break;
  case intsignal_ena:
    chan.signal_ena = value;
    break;
  case intclear:
    chan.intstatus &= ~value;
    break;
  default:
    ++unknown;
    break;
  }
}

} // namespace vtr::designware::testing
