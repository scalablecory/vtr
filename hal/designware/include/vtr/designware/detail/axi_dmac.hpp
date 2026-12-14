// The bodies of axi_dmac.hpp's controller (the contract and the sequences are there).
#pragma once

#include <vtr/barrier/dma.hpp>
#include <vtr/designware/axi_dmac.hpp>

namespace vtr::designware {

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_result<void> axi_dmac<B, Domain, Channels>::start() noexcept {
  using namespace axi_regs;
  if (!cfg_.valid() || cfg_.channels > Channels)
    return std::unexpected(dma_error::invalid_argument);
  for (const channel_state& c : ch_)
    if (c.claimed)
      return std::unexpected(dma_error::busy);
  started_ = false;
  compver_ = rd(compver);
  if (compver_ == 0xffff'ffffu) {
    ++stats_.gone;
    return std::unexpected(dma_error::fault);
  }
  wr(reset, reset_rst);
  unsigned k = 0;
  while ((rd(reset) & reset_rst) != 0 && ++k < cfg_.stop_polls) {
  }
  if (k == cfg_.stop_polls)
    return std::unexpected(dma_error::fault);
  for (unsigned i = 0; i < cfg_.channels; ++i) {
    wr(ch(i, intsignal_ena), 0);
    wr(ch(i, intclear), 0xffff'ffffu);
    ch_[i].running = ch_[i].wedged = false;
  }
  wr(common_intsignal_ena, 0);
  wr(common_intclear, 0xffff'ffffu);
  wr(cfg, cfg_dmac_en | (cfg_.interrupts ? cfg_int_en : 0u));
  started_ = true;
  return {};
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_result<typename axi_dmac<B, Domain, Channels>::channel>
axi_dmac<B, Domain, Channels>::claim(unsigned index, std::span<axi_lli> items) noexcept {
  if (!started_ || index >= cfg_.channels)
    return std::unexpected(dma_error::not_started);
  channel_state& c = ch_[index];
  if (c.claimed)
    return std::unexpected(dma_error::in_use);
  if (items.empty() || (reinterpret_cast<std::uintptr_t>(items.data()) & 63u) != 0)
    return std::unexpected(dma_error::invalid_argument);
  const auto a = domain_->map_static(std::as_bytes(items));
  if (!a)
    return std::unexpected(dma_error::unaddressable);
  c.items = items;
  c.items_bus = a->value;
  c.claimed = true;
  c.running = false;
  c.last = {};
  return channel(this, index);
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
void axi_dmac<B, Domain, Channels>::release(unsigned index) noexcept {
  channel_state& c = ch_[index];
  if (c.running)
    (void)finish(index, halt(index) ? dma_state::stopped : dma_state::failed, dma_error::fault,
                 false);
  domain_->unmap_static(std::as_bytes(c.items));
  c.items = {};
  c.claimed = false;
  ++c.generation; // a ticket from before the release is stale
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_error axi_dmac<B, Domain, Channels>::check_plan(const channel_state& c, const dma_plan& plan,
                                                     std::uint32_t& out_items,
                                                     std::uint32_t& out_total) const noexcept {
  if (plan.blocks.empty())
    return dma_error::invalid_argument;
  const std::uint32_t w = plan.width_bytes;
  if ((w != 1 && w != 2 && w != 4) || msize_code(plan.burst) < 0 || plan.priority > 7 ||
      (plan.flow != dma_flow::mem_to_mem && plan.handshake >= cfg_.handshakes) ||
      static_cast<std::uint8_t>(plan.flow) > 2)
    return dma_error::unsupported;
  std::uint64_t items = 0, total = 0;
  for (const dma_block& b : plan.blocks) {
    if (b.bytes == 0)
      return dma_error::invalid_argument;
    if (b.bytes % w != 0 || b.source % w != 0 || b.destination % w != 0)
      return dma_error::unsupported;
    const std::uint64_t n = b.bytes / w;
    items += (n + cfg_.max_block_items - 1) / cfg_.max_block_items;
    total += b.bytes;
  }
  if (items > c.items.size() || total > 0xffff'ffffu)
    return dma_error::unsupported;
  out_items = static_cast<std::uint32_t>(items);
  out_total = static_cast<std::uint32_t>(total);
  return dma_error{};
}

// The chain: each block in pieces of at most max_block_items, linked in order, the last
// marked; every item valid.
template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
void axi_dmac<B, Domain, Channels>::write_items(channel_state& c, const dma_plan& plan) noexcept {
  using namespace axi_regs;
  const std::uint32_t w = plan.width_bytes;
  const std::uint32_t wc = w == 1 ? 0u : w == 2 ? 1u : 2u;
  const auto ms = static_cast<std::uint32_t>(msize_code(plan.burst));
  const std::uint32_t base = (wc << ctl_src_width_shift) | (wc << ctl_dst_width_shift) |
                             (ms << ctl_src_msize_shift) | (ms << ctl_dst_msize_shift);
  std::uint32_t k = 0;
  for (const dma_block& b : plan.blocks) {
    const std::uint32_t per = cfg_.max_block_items * w;
    for (std::uint32_t off = 0; off < b.bytes; off += per, ++k) {
      const std::uint32_t len = b.bytes - off < per ? b.bytes - off : per;
      axi_lli& it = c.items[k];
      it = {};
      it.sar = b.source + (b.source_fixed ? 0u : off);
      it.dar = b.destination + (b.destination_fixed ? 0u : off);
      it.block_ts = len / w - 1;
      it.llp = k + 1 < c.used ? c.items_bus + (k + 1) * sizeof(axi_lli) : 0;
      it.ctl_lo = base | (b.source_fixed ? ctl_src_fixed : 0u) |
                  (b.destination_fixed ? ctl_dst_fixed : 0u);
      it.ctl_hi = ctl_h_lli_valid | (k + 1 == c.used ? ctl_h_lli_last : 0u);
    }
  }
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_result<dma_ticket> axi_dmac<B, Domain, Channels>::begin(unsigned index,
                                                            const dma_plan& plan) noexcept {
  channel_state& state = ch_[index];
  if (!started_)
    return std::unexpected(dma_error::not_started);
  if (state.running)
    return std::unexpected(dma_error::busy);
  if (state.wedged)
    return std::unexpected(dma_error::fault);
  std::uint32_t used = 0, total = 0;
  if (const dma_error e = check_plan(state, plan, used, total); e != dma_error{})
    return std::unexpected(e);
  state.used = used;
  write_items(state, plan);
  // The items reach memory before the engine fetches them, and the CPU's view is dropped
  // when they come back: mapped both ways while the transfer runs.
  const std::span<std::byte> bytes = std::as_writable_bytes(state.items.first(used));
  state.items_lease = vtr::lease::borrow(bytes);
  state.items_lease.append(static_cast<std::uint32_t>(bytes.size()));
  const auto m = domain_->map(state.items_lease, machine::dma_direction::both);
  if (!m || m->value != state.items_bus) { // the memory claim() mapped: cannot differ
    if (m)
      domain_->unmap(state.items_lease, machine::dma_direction::both);
    state.items_lease.reset();
    return std::unexpected(dma_error::unaddressable);
  }
  program(index, plan);
  ++state.generation;
  state.total = total;
  state.width = plan.width_bytes;
  state.running = true;
  state.last = {};
  return dma_ticket{static_cast<std::uint8_t>(index), state.generation};
}

// The channel's registers for `plan` (its items written), then the enable.
template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
void axi_dmac<B, Domain, Channels>::program(unsigned index, const dma_plan& plan) noexcept {
  using namespace axi_regs;
  const std::uint64_t first = ch_[index].items_bus;
  const std::uint32_t per = plan.handshake & cfg_per_mask;
  std::uint32_t cl = (cfg_multblk_ll << cfg_src_multblk_shift) |
                     (cfg_multblk_ll << cfg_dst_multblk_shift);
  if (plan.flow == dma_flow::peripheral_to_mem)
    cl |= per << cfg_src_per_shift;
  else if (plan.flow == dma_flow::mem_to_peripheral)
    cl |= per << cfg_dst_per_shift;
  const std::uint32_t ch_cfg = (static_cast<std::uint32_t>(plan.flow) & cfg_h_tt_fc_mask) |
                               (std::uint32_t{plan.priority} << cfg_h_prior_shift);
  wr(ch(index, intclear), 0xffff'ffffu);
  wr(ch(index, intstatus_ena), int_dma_tfr | int_errors | int_suspended | int_disabled |
                                   int_aborted);
  wr(ch(index, intsignal_ena), cfg_.interrupts ? int_dma_tfr | int_errors : 0u);
  wr(ch(index, cfg_l), cl);
  wr(ch(index, cfg_h), ch_cfg);
  wr(ch(index, llp_l), static_cast<std::uint32_t>(first));
  wr(ch(index, llp_h), static_cast<std::uint32_t>(first >> 32));
  barrier::dma_wmb(); // the items and the registers before the enable (decision 0095)
  wr(chen_l, (1u << index) | (1u << (index + chen_we_shift)));
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
bool axi_dmac<B, Domain, Channels>::stale(unsigned index, dma_ticket t) noexcept {
  if (t.channel == index && t.generation == ch_[index].generation)
    return false;
  ++stats_.stale;
  return true;
}

// Reads CHEN until the channel's enable is clear, at most stop_polls times; all ones (a
// dropped link: the engine is out of reach) counts as idle.
template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
bool axi_dmac<B, Domain, Channels>::wait_idle(unsigned index) noexcept {
  for (unsigned k = 0; k < cfg_.stop_polls; ++k) {
    const std::uint32_t v = rd(axi_regs::chen_l);
    if (v == 0xffff'ffffu) {
      ++stats_.gone;
      return true;
    }
    if ((v & (1u << index)) == 0)
      return true;
  }
  return false;
}

// The disable, then the abort; false (and the channel wedged) when neither ends it.
template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
bool axi_dmac<B, Domain, Channels>::halt(unsigned index) noexcept {
  using namespace axi_regs;
  wr(chen_l, 1u << (index + chen_we_shift));
  if (wait_idle(index))
    return true;
  ++stats_.aborts;
  wr(chen_h, (1u << index) | (1u << (index + chen_we_shift)));
  if (wait_idle(index))
    return true;
  ++stats_.wedged;
  ch_[index].wedged = true;
  return false;
}

// The transfer's end: status cleared, signals masked, the items unmapped and then read for
// what moved (all of it when `all`).
template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_status axi_dmac<B, Domain, Channels>::finish(unsigned index, dma_state state, dma_error e,
                                                 bool all) noexcept {
  using namespace axi_regs;
  channel_state& c = ch_[index];
  const std::uint32_t status_items = all ? 0u : rd(ch(index, status));
  wr(ch(index, intsignal_ena), 0);
  wr(ch(index, intclear), 0xffff'ffffu);
  domain_->unmap(c.items_lease, machine::dma_direction::both);
  c.items_lease.reset();
  barrier::dma_rmb(); // the status that says it ended before the items it wrote back
  std::uint32_t moved = c.total;
  if (!all)
    moved = status_items == 0xffff'ffffu
                ? 0u
                : chain_progress(c.items.first(c.used), c.width, status_items, c.total);
  c.running = false;
  c.last = {state, state == dma_state::done ? dma_error{} : e, moved};
  return c.last;
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_status axi_dmac<B, Domain, Channels>::check(unsigned index, dma_ticket t) noexcept {
  if (stale(index, t))
    return {dma_state::stale, dma_error{}, 0};
  if (!ch_[index].running)
    return ch_[index].last;
  const channel_event ev = decode_intstatus(rd(ch(index, axi_regs::ch_intstatus)));
  if (ev.gone) {
    ++stats_.gone;
    ch_[index].running = false;
    domain_->unmap(ch_[index].items_lease, machine::dma_direction::both);
    ch_[index].items_lease.reset();
    ch_[index].last = {dma_state::failed, dma_error::fault, 0};
    return ch_[index].last;
  }
  if (ev.error) {
    ++stats_.faults;
    (void)halt(index); // an error leaves the channel disabled; make sure of it (or wedged)
    return finish(index, dma_state::failed, dma_error::fault, false);
  }
  if (!ev.done)
    return {dma_state::running, dma_error{}, 0};
  // DMA_TFR with the enable still set is not an end the engine finished: stop it.
  if ((rd(axi_regs::chen_l) & (1u << index)) != 0 && !halt(index))
    return finish(index, dma_state::failed, dma_error::fault, false);
  return finish(index, dma_state::done, dma_error{}, true);
}

template <regs::bus B, machine::dma_domain Domain, std::size_t Channels>
dma_status axi_dmac<B, Domain, Channels>::stop(unsigned index, dma_ticket t) noexcept {
  if (stale(index, t))
    return {dma_state::stale, dma_error{}, 0};
  if (!ch_[index].running)
    return ch_[index].last;
  // A transfer that ended while the stop was on its way reports as it ended.
  const dma_status seen = check(index, t);
  if (seen.state != dma_state::running)
    return seen;
  if (!halt(index))
    return finish(index, dma_state::failed, dma_error::fault, false);
  return finish(index, dma_state::stopped, dma_error::canceled, false);
}

} // namespace vtr::designware
