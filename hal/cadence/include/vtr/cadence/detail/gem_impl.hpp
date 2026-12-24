// The bodies of cadence::gem_mdio's and gem_device's member functions
// (vtr/cadence/gem.hpp, which declares them with their contracts). Part of gem.hpp, which
// includes it at its end; included first, it includes gem.hpp, which then finishes this
// file's definitions.
#pragma once

#include <vtr/cadence/gem.hpp> // IWYU pragma: keep

namespace vtr::cadence {

template <regs::bus B>
std::expected<std::uint16_t, phy::mdio_error> gem_mdio<B>::read(std::uint8_t phy,
                                                                std::uint8_t reg) noexcept {
  if (phy > phy::max_address || reg > phy::max_c22_register)
    return std::unexpected(phy::mdio_error::bad_frame);
  return frame(gem_bits::mntnc_c22 | gem_bits::mntnc_op_read | field(phy, reg));
}

template <regs::bus B>
std::expected<void, phy::mdio_error> gem_mdio<B>::write(std::uint8_t phy, std::uint8_t reg,
                                                        std::uint16_t v) noexcept {
  if (phy > phy::max_address || reg > phy::max_c22_register)
    return std::unexpected(phy::mdio_error::bad_frame);
  return done(frame(gem_bits::mntnc_c22 | gem_bits::mntnc_op_write | field(phy, reg) | v));
}

template <regs::bus B>
std::expected<std::uint16_t, phy::mdio_error>
gem_mdio<B>::read45(std::uint8_t port, std::uint8_t devad, std::uint16_t reg) noexcept {
  if (port > phy::max_address || devad > phy::max_address)
    return std::unexpected(phy::mdio_error::bad_frame);
  if (auto a = frame(gem_bits::mntnc_op_addr | field(port, devad) | reg); !a)
    return a;
  return frame(gem_bits::mntnc_op_read45 | field(port, devad));
}

template <regs::bus B>
std::expected<void, phy::mdio_error> gem_mdio<B>::write45(std::uint8_t port, std::uint8_t devad,
                                                          std::uint16_t reg,
                                                          std::uint16_t v) noexcept {
  if (port > phy::max_address || devad > phy::max_address)
    return std::unexpected(phy::mdio_error::bad_frame);
  if (auto a = frame(gem_bits::mntnc_op_addr | field(port, devad) | reg); !a)
    return done(a);
  return done(frame(gem_bits::mntnc_op_write | field(port, devad) | v));
}

template <regs::bus B>
std::expected<void, phy::mdio_error>
gem_mdio<B>::done(std::expected<std::uint16_t, phy::mdio_error> r) noexcept {
  if (!r)
    return std::unexpected(r.error());
  return {};
}

template <regs::bus B>
bool gem_mdio<B>::idle() noexcept {
  for (std::uint32_t i = 0; i < gem_mdio_polls; ++i)
    if (r_.template read<gem_reg::nwstatus>().raw() & gem_bits::nwstatus_mdio_idle)
      return true;
  return false;
}

template <regs::bus B>
std::expected<std::uint16_t, phy::mdio_error> gem_mdio<B>::frame(std::uint32_t v) noexcept {
  if (!idle())
    return std::unexpected(phy::mdio_error::timeout);
  r_.template write<gem_reg::phymntnc>(v);
  if (!idle())
    return std::unexpected(phy::mdio_error::timeout);
  return static_cast<std::uint16_t>(r_.template read<gem_reg::phymntnc>().raw());
}

template <regs::bus B, machine::dma_domain Dma>
std::expected<void, gem_init_error>
gem_device<B, Dma>::init(B bus, Dma& dma, std::span<std::byte> mem, buffer_pool& rx_pool,
                         const gem_config& cfg) noexcept {
  shutdown();
  failed_ = false;
  if (!valid_ring(cfg.rx_ring) || !valid_ring(cfg.tx_ring) ||
      (cfg.pclk_hz != 0 && gem_mdc_divider(cfg.pclk_hz) < 0))
    return std::unexpected(gem_init_error::bad_config);
  if (mem.size() < memory_needed(cfg.rx_ring, cfg.tx_ring) ||
      reinterpret_cast<std::uintptr_t>(mem.data()) % gem_ring_align != 0)
    return std::unexpected(gem_init_error::no_memory);
  r_ = regs::block<B>(bus);
  dma_ = &dma;
  cfg_ = cfg;
  const std::uint32_t mid =
      (r_.template read<gem_reg::modid>().raw() >> gem_bits::modid_shift) & gem_bits::modid_mask;
  if (mid < 2 || mid == gem_bits::modid_mask) // all ones: a bus on which nobody answers
    return std::unexpected(gem_init_error::not_gem);
  const std::uint32_t dcfg6 = r_.template read<gem_reg::dcfg6>().raw();
  if (!(dcfg6 & gem_bits::dcfg6_addr64))
    return std::unexpected(gem_init_error::unsupported);
  queues_ = dcfg6 & gem_bits::dcfg6_queues;
  const std::uint32_t dcfg1 = r_.template read<gem_reg::dcfg1>().raw();
  isr_write_clear_ = !(dcfg1 & gem_bits::dcfg1_irq_read_clear);
  started_ = true;
  quiesce();

  mac_ = cfg.mac;
  if (mac_ == io::mac_address{}) {
    const std::uint32_t lo = r_.template read<gem_reg::spaddr1lo>().raw();
    const std::uint32_t hi = r_.template read<gem_reg::spaddr1hi>().raw();
    for (int i = 0; i < 4; ++i)
      mac_.bytes[i] = static_cast<std::uint8_t>(lo >> (8 * i));
    mac_.bytes[4] = static_cast<std::uint8_t>(hi);
    mac_.bytes[5] = static_cast<std::uint8_t>(hi >> 8);
  }
  if (mac_ == io::mac_address{} || mac_.is_multicast())
    return fail(gem_init_error::no_mac);
  // Low then high: the high word's write makes the address active.
  r_.template write<gem_reg::spaddr1lo>(
      std::uint32_t{mac_.bytes[0]} | (std::uint32_t{mac_.bytes[1]} << 8) |
      (std::uint32_t{mac_.bytes[2]} << 16) | (std::uint32_t{mac_.bytes[3]} << 24));
  r_.template write<gem_reg::spaddr1hi>(std::uint32_t{mac_.bytes[4]} |
                                        (std::uint32_t{mac_.bytes[5]} << 8));
  // Every multicast group (mDNS, IPv6 neighbour discovery): all 64 hash buckets.
  r_.template write<gem_reg::hashlo>(0xffffffffu);
  r_.template write<gem_reg::hashhi>(0xffffffffu);
  const std::uint32_t dbw_def = (dcfg1 >> gem_bits::dcfg1_dbw_shift) & 7;
  const std::uint32_t dbw = dbw_def >= 4 ? 2 : dbw_def >= 2 ? 1 : 0; // 128, 64, 32 bits
  // MDC at or below 2.5 MHz from the pclk given, else the divider as found.
  const std::uint32_t mdc =
      cfg.pclk_hz != 0
          ? static_cast<std::uint32_t>(gem_mdc_divider(cfg.pclk_hz)) << gem_bits::nwcfg_mdc_shift
          : r_.template read<gem_reg::nwcfg>().raw() & gem_bits::nwcfg_mdc_mask;
  nwcfg_ = mdc | (dbw << gem_bits::nwcfg_dbw_shift) | gem_bits::nwcfg_fcs_remove |
           gem_bits::nwcfg_mcast_hash | gem_bits::nwcfg_fd | gem_bits::nwcfg_gige;
  r_.template write<gem_reg::nwcfg>(nwcfg_);
  r_.template write<gem_reg::dmacfg>(
      gem_bits::dmacfg_addr64 | ((gem_rx_buffer_bytes / 64) << gem_bits::dmacfg_rxbuf_shift) |
      gem_bits::dmacfg_rx_pbuf_full | gem_bits::dmacfg_tx_pbuf_full | gem_bits::dmacfg_burst16);

  // The span mapped is the one kept and later unmapped, kept before its address is
  // checked, so a translating domain's unusable mapping is ended by fail() too.
  const auto ring_mem = mem.first(memory_needed(cfg.rx_ring, cfg.tx_ring));
  const auto mapped = dma.map_static(ring_mem);
  if (!mapped)
    return fail(gem_init_error::no_memory);
  mem_ = ring_mem;
  if (mapped->value % gem_ring_align != 0 ||
      (mapped->value >> 32) != ((mapped->value + ring_mem.size() - 1) >> 32))
    return fail(gem_init_error::no_memory);
  mem_dma_ = *mapped;
  std::memset(mem_.data(), 0, mem_.size());
  rx_ring_ = mem_.data();
  tx_ring_ = rx_ring_ + std::size_t{cfg.rx_ring} * gem_desc_bytes;
  park_ = tx_ring_ + std::size_t{cfg.tx_ring} * gem_desc_bytes;
  rxn_ = cfg.rx_ring;
  txn_ = cfg.tx_ring;
  rx_next_ = rx_tail_ = rx_count_ = tx_clean_ = tx_tail_ = 0;
  spare_count_ = 0;
  discarding_ = false;

  // Every descriptor the driver's: receive used, transmit used; wrap on the last.
  for (std::uint16_t i = 0; i < rxn_; ++i)
    detail::store32(rx_desc(i), gem_bits::rx_used | (i + 1 == rxn_ ? gem_bits::rx_wrap : 0));
  for (std::uint16_t i = 0; i < txn_; ++i)
    detail::store32(tx_desc(i) + 4, gem_bits::tx_used | (i + 1 == txn_ ? gem_bits::tx_wrap : 0));
  // The parked pair for the priority queues.
  const std::uint64_t park_dma = static_dma(park_);
  detail::store32(park_,
                  static_cast<std::uint32_t>(park_dma) | gem_bits::rx_used | gem_bits::rx_wrap);
  detail::store32(park_ + 8, static_cast<std::uint32_t>(park_dma >> 32));
  detail::store32(park_ + gem_desc_bytes + 4, gem_bits::tx_used | gem_bits::tx_wrap);
  const std::uint32_t hi = static_cast<std::uint32_t>(mem_dma_.value >> 32);
  r_.template write<gem_reg::rbqph>(hi);
  r_.template write<gem_reg::tbqph>(hi);
  r_.template write<gem_reg::rxqbase>(static_cast<std::uint32_t>(static_dma(rx_ring_)));
  r_.template write<gem_reg::txqbase>(static_cast<std::uint32_t>(static_dma(tx_ring_)));
  for (unsigned q = 1; q < gem_max_queues; ++q)
    if (queues_ & (1u << q)) {
      write_at(gem_reg::q_rxqbase + 4 * (q - 1), static_cast<std::uint32_t>(park_dma));
      write_at(gem_reg::q_txqbase + 4 * (q - 1),
               static_cast<std::uint32_t>(park_dma + gem_desc_bytes));
    }

  for (std::uint16_t i = 0; i < rxn_; ++i) {
    vtr::lease l = rx_pool.try_acquire();
    if (l.empty() || l.capacity() < gem_rx_buffer_bytes)
      return fail(gem_init_error::no_buffers); // `l` goes back to its pool here
    spares_[spare_count_++] = std::move(l);
  }
  refill(); // before the receiver is on: the buffers the domain refuses wait as spares
  nwctrl_ = gem_bits::nwctrl_mpe | gem_bits::nwctrl_te | gem_bits::nwctrl_re;
  barrier::dma_wmb(); // the rings before the device reads them
  r_.template write<gem_reg::nwctrl>(nwctrl_);
  ready_ = true;
  if (cfg.interrupts)
    r_.template write<gem_reg::ier>(gem_bits::isr_enabled);
  return {};
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::set_link(const phy::link_status& s) noexcept {
  if (!ready_ || !s.up)
    return false;
  std::uint32_t v =
      nwcfg_ & ~(gem_bits::nwcfg_gige | gem_bits::nwcfg_speed100 | gem_bits::nwcfg_fd);
  if (s.mbps >= 1000)
    v |= gem_bits::nwcfg_gige;
  else if (s.mbps == 100)
    v |= gem_bits::nwcfg_speed100;
  if (s.full_duplex)
    v |= gem_bits::nwcfg_fd;
  if (v == nwcfg_)
    return false;
  nwcfg_ = v;
  r_.template write<gem_reg::nwcfg>(v);
  ++stats_.link_changes;
  return true;
}

template <regs::bus B, machine::dma_domain Dma>
std::uint32_t gem_device<B, Dma>::acknowledge() noexcept {
  if (!started_)
    return 0;
  const std::uint32_t v = r_.template read<gem_reg::isr>().raw();
  if (v != 0 && isr_write_clear_)
    write_at(gem_reg::isr::offset, v);
  if (v != 0)
    ++stats_.interrupts;
  if (v & gem_bits::isr_rx_overrun)
    ++stats_.rx_overruns;
  if (v & gem_bits::isr_resp_not_ok)
    ++stats_.bus_errors;
  return v;
}

template <regs::bus B, machine::dma_domain Dma>
void gem_device<B, Dma>::shutdown() noexcept {
  if (!started_)
    return;
  quiesce();
  release_all();
}

template <regs::bus B, machine::dma_domain Dma>
io::outcome<void> gem_device<B, Dma>::try_transmit(vtr::lease l) {
  if (!ready_)
    io::raise_packet_failure(stop_code());
  settle_tx();
  if (failed_)
    io::raise_packet_failure(stop_code());
  if (!io::frame_fits(capabilities().mtu, l.bytes()))
    io::raise_packet_failure(io::error::invalid_argument);
  if (tx_in_flight() + 1 >= txn_) {
    ++stats_.tx_full;
    return std::unexpected(io::error::no_buffer_space);
  }
  const auto mapped = dma_->map(l, machine::dma_direction::to_device);
  if (!mapped) {
    ++stats_.dma_map_failures;
    return std::unexpected(io::error::no_buffer_space);
  }
  const std::uint16_t s = tx_tail_;
  std::byte* d = tx_desc(s);
  detail::store32(d, static_cast<std::uint32_t>(mapped->value));
  detail::store32(d + 8, static_cast<std::uint32_t>(mapped->value >> 32));
  barrier::dma_wmb(); // the address before ownership
  detail::store32(d + 4, static_cast<std::uint32_t>(l.size()) | gem_bits::tx_last |
                             (s + 1 == txn_ ? gem_bits::tx_wrap : 0));
  tx_lease_[s] = std::move(l);
  tx_tail_ = next(s, txn_);
  barrier::dma_wmb(); // the descriptor before the start
  r_.template write<gem_reg::nwctrl>(nwctrl_ | gem_bits::nwctrl_tstart);
  ++stats_.tx_frames;
  return {};
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::poll() noexcept {
  bool progress = false;
  if (ready_) {
    progress = settle_tx();
    if (ready_ && tx_clean_ != tx_tail_ && check_tx())
      progress = true;
    if (spare_count_ > 0 && refill())
      progress = true;
  }
  if (waiter_ && (waiter_->canceled_ || !ready_ || rx_available())) {
    receive_awaiter* w = waiter_;
    std::optional<io::completion<std::size_t>> r;
    if (!w->canceled_ && ready_) {
      r = take_rx(w->l_);
      if (!r) // only dropped write-backs: keep waiting
        return true;
    } else if (!w->canceled_) {
      r = io::completion<std::size_t>{std::unexpected(stop_code()), std::move(w->l_)};
    }
    waiter_ = nullptr;
    w->reg_.unregister();
    if (r)
      w->result_ = std::move(*r);
    w->done_ = true;
    w->h_.resume();
    progress = true;
  }
  return progress;
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::receive_awaiter::await_ready() noexcept {
  if (t_.requested()) {
    canceled_ = true;
    return true;
  }
  if (!d_->ready_)
    return true;
  if (d_->waiter_ != nullptr) {
    // One receive at a time: a second fails at once with its lease.
    result_ = {std::unexpected(io::error::no_buffer_space), std::move(l_)};
    done_ = true;
    return true;
  }
  if (d_->rx_available())
    if (auto r = d_->take_rx(l_)) {
      result_ = std::move(*r);
      done_ = true;
      return true;
    }
  return false;
}

template <regs::bus B, machine::dma_domain Dma>
void gem_device<B, Dma>::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  h_ = h;
  d_->waiter_ = this;
  reg_.self = this;
  t_.register_callback(reg_, [](io::cancel_registration* r) noexcept {
    // Completed at the next poll(); cancellation callbacks never resume.
    static_cast<hook*>(r)->self->canceled_ = true;
  });
}

template <regs::bus B, machine::dma_domain Dma>
io::completion<std::size_t> gem_device<B, Dma>::receive_awaiter::await_resume() {
  if (done_ && !canceled_)
    return io::packet_received(std::move(result_));
  return io::packet_received(
      {std::unexpected(canceled_ ? io::error::canceled : d_->stop_code()), std::move(l_)});
}

template <regs::bus B, machine::dma_domain Dma>
void gem_device<B, Dma>::quiesce() noexcept {
  r_.template write<gem_reg::nwctrl>(0);
  wait_tx_stopped();
  r_.template write<gem_reg::idr>(gem_bits::isr_all);
  for (unsigned q = 1; q < gem_max_queues; ++q)
    if (queues_ & (1u << q)) {
      write_at(gem_reg::q_idr + 4 * (q - 1), 0xffffffffu);
      (void)read_at(gem_reg::q_isr + 4 * (q - 1));
      if (isr_write_clear_)
        write_at(gem_reg::q_isr + 4 * (q - 1), 0xffffffffu);
    }
  r_.template write<gem_reg::txstatus>(gem_bits::txstatus_all);
  r_.template write<gem_reg::rxstatus>(gem_bits::rxstatus_all);
  (void)r_.template read<gem_reg::isr>();
  if (isr_write_clear_)
    write_at(gem_reg::isr::offset, gem_bits::isr_all);
  r_.template write<gem_reg::nwctrl>(gem_bits::nwctrl_clrstat);
  ready_ = false;
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::wait_tx_stopped() noexcept {
  bool stopped = false;
  for (std::uint32_t i = 0; i < gem_tx_stop_polls && !stopped; ++i)
    stopped = !(r_.template read<gem_reg::txstatus>().raw() & gem_bits::txstatus_go);
  stats_.tx_stop_timeouts += stopped ? 0 : 1;
  return stopped;
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::check_tx() noexcept {
  const std::uint32_t st = r_.template read<gem_reg::txstatus>().raw();
  if (st & gem_bits::txstatus_errors) {
    reset_tx();
    return true;
  }
  if (!(st & gem_bits::txstatus_go)) {
    // The ring was ordered before the first start; every start is preceded by one all
    // the same, so no path to the doorbell lacks it (decision 0095 item 3).
    barrier::dma_wmb();
    r_.template write<gem_reg::nwctrl>(nwctrl_ | gem_bits::nwctrl_tstart);
    ++stats_.tx_restarts;
  }
  return false;
}

template <regs::bus B, machine::dma_domain Dma>
void gem_device<B, Dma>::reset_tx() noexcept {
  ++stats_.tx_resets;
  r_.template write<gem_reg::nwctrl>(nwctrl_ & ~gem_bits::nwctrl_te);
  if (!wait_tx_stopped()) {
    failed_ = true;
    ready_ = false;
    return;
  }
  (void)reclaim_tx();
  for (; tx_clean_ != tx_tail_; tx_clean_ = next(tx_clean_, txn_)) {
    ++stats_.tx_dropped;
    release(tx_lease_[tx_clean_], machine::dma_direction::to_device);
  }
  for (std::uint16_t i = 0; i < txn_; ++i) {
    detail::store32(tx_desc(i), 0);
    detail::store32(tx_desc(i) + 8, 0);
    detail::store32(tx_desc(i) + 4, gem_bits::tx_used | (i + 1 == txn_ ? gem_bits::tx_wrap : 0));
  }
  tx_clean_ = tx_tail_ = 0;
  r_.template write<gem_reg::txstatus>(gem_bits::txstatus_all);
  r_.template write<gem_reg::txqbase>(static_cast<std::uint32_t>(static_dma(tx_ring_)));
  barrier::dma_wmb(); // the ring before transmit is enabled again
  r_.template write<gem_reg::nwctrl>(nwctrl_);
}

template <regs::bus B, machine::dma_domain Dma>
std::unexpected<gem_init_error> gem_device<B, Dma>::fail(gem_init_error e) noexcept {
  quiesce();
  release_all();
  return std::unexpected(e);
}

template <regs::bus B, machine::dma_domain Dma>
void gem_device<B, Dma>::release_all() noexcept {
  for (std::uint16_t s = 0; s < gem_max_ring; ++s) {
    release(rx_lease_[s], machine::dma_direction::from_device);
    release(tx_lease_[s], machine::dma_direction::to_device);
    spares_[s].reset(); // never mapped
  }
  spare_count_ = 0;
  if (!mem_.empty())
    dma_->unmap_static(mem_);
  mem_ = {};
  ready_ = false;
  started_ = false;
  rxn_ = txn_ = 0;
  rx_next_ = rx_tail_ = rx_count_ = tx_clean_ = tx_tail_ = 0;
}

template <regs::bus B, machine::dma_domain Dma>
void gem_device<B, Dma>::release(vtr::lease& l, machine::dma_direction dir) noexcept {
  if (l.empty())
    return;
  dma_->unmap(l, dir);
  l.reset();
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::refill() noexcept {
  bool posted = false;
  // The descriptors and buffers read before (take_rx, the stack) are read before any
  // is handed back (decision 0095: a load, then a store that returns the slot).
  barrier::dma_rmb();
  while (spare_count_ > 0 && rx_count_ < rxn_) {
    vtr::lease& l = spares_[spare_count_ - 1];
    l.clear();
    const auto mapped = dma_->map(l, machine::dma_direction::from_device);
    if (!mapped) {
      ++stats_.dma_map_failures;
      break;
    }
    if (mapped->value % 8 != 0) {
      ++stats_.rx_misaligned;
      dma_->unmap(l, machine::dma_direction::from_device);
      l.reset();
      --spare_count_;
      continue;
    }
    std::byte* d = rx_desc(rx_tail_);
    detail::store32(d + 8, static_cast<std::uint32_t>(mapped->value >> 32));
    detail::store32(d + 4, 0);
    barrier::dma_wmb(); // the rest before ownership
    detail::store32(d, static_cast<std::uint32_t>(mapped->value) |
                           (rx_tail_ + 1 == rxn_ ? gem_bits::rx_wrap : 0));
    rx_lease_[rx_tail_] = std::move(l);
    --spare_count_;
    rx_tail_ = next(rx_tail_, rxn_);
    ++rx_count_;
    posted = true;
  }
  if (posted && ready_) {
    // The posts visible before the status is read: if the device read the first one
    // before it was written, the bit is set by then.
    barrier::dma_mb();
    if (r_.template read<gem_reg::rxstatus>().raw() & gem_bits::rxstatus_bna) {
      // Cleared first: a stop after the restart (the device found another descriptor
      // it does not own) sets it again for the next refill.
      r_.template write<gem_reg::rxstatus>(gem_bits::rxstatus_bna);
      r_.template write<gem_reg::nwctrl>(nwctrl_);
      ++stats_.rx_restarts;
    }
  }
  return posted;
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::reclaim_tx() noexcept {
  bool any = false;
  while (tx_clean_ != tx_tail_) {
    const std::uint32_t w1 = detail::load32(tx_desc(tx_clean_) + 4);
    if (!(w1 & gem_bits::tx_used))
      break;
    barrier::dma_rmb(); // done with the buffer before it is handed on
    if (w1 & gem_bits::tx_errors) {
      ++stats_.tx_errors;
      tx_error_seen_ = true;
    }
    release(tx_lease_[tx_clean_], machine::dma_direction::to_device);
    tx_clean_ = next(tx_clean_, txn_);
    any = true;
  }
  return any;
}

template <regs::bus B, machine::dma_domain Dma>
bool gem_device<B, Dma>::settle_tx() noexcept {
  const bool any = reclaim_tx();
  if (tx_error_seen_) {
    if (r_.template read<gem_reg::txstatus>().raw() & gem_bits::txstatus_errors)
      reset_tx();
    tx_error_seen_ = false;
  }
  return any;
}

template <regs::bus B, machine::dma_domain Dma>
std::optional<io::completion<std::size_t>> gem_device<B, Dma>::take_rx(vtr::lease& fresh) noexcept {
  std::optional<io::completion<std::size_t>> out;
  bool consumed = false;
  while (!out && rx_available()) {
    barrier::dma_rmb(); // used before the other words and the buffer
    const std::uint16_t s = rx_next_;
    const std::uint32_t w1 = detail::load32(rx_desc(s) + 4);
    vtr::lease filled = std::move(rx_lease_[s]);
    dma_->unmap(filled, machine::dma_direction::from_device);
    rx_next_ = next(s, rxn_);
    --rx_count_;
    consumed = true;
    const bool sof = w1 & gem_bits::rx_sof, eof = w1 & gem_bits::rx_eof;
    if (discarding_ || !sof || !eof) { // a frame over several buffers: dropped whole
      if (!discarding_)
        ++stats_.rx_fragmented;
      discarding_ = !eof;
      spares_[spare_count_++] = std::move(filled);
      continue;
    }
    const std::uint32_t len = w1 & gem_bits::rx_len_mask;
    if (len == 0 || len > filled.tailroom() || len > gem_rx_buffer_bytes) {
      ++stats_.rx_bad_length;
      spares_[spare_count_++] = std::move(filled);
      continue;
    }
    ++stats_.rx_frames;
    if (fresh.capacity() >= gem_rx_buffer_bytes) {
      filled.set_region(0, len);
      spares_[spare_count_++] = std::move(fresh);
      out = io::completion<std::size_t>{std::size_t{len}, std::move(filled)};
    } else if (len > fresh.tailroom()) {
      ++stats_.rx_too_long;
      spares_[spare_count_++] = std::move(filled);
      out = io::completion<std::size_t>{std::unexpected(io::error::message_too_long),
                                        std::move(fresh)};
    } else {
      ++stats_.rx_copied;
      std::memcpy(fresh.append(len).data(), filled.storage(), len);
      spares_[spare_count_++] = std::move(filled);
      out = io::completion<std::size_t>{std::size_t{len}, std::move(fresh)};
    }
  }
  if (consumed)
    refill();
  return out;
}

} // namespace vtr::cadence
