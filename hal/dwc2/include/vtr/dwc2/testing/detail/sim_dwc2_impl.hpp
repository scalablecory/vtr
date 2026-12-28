// The bodies of sim_dwc2.hpp's functions. Their declarations and contracts are in
// `../sim_dwc2.hpp`, which includes this file at its end; included first, it includes
// sim_dwc2.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/dwc2/testing/sim_dwc2.hpp> // IWYU pragma: keep

namespace vtr::dwc2::testing {

inline std::expected<dma_addr, machine::dma_error> host_dma::map(const lease& buffer,
                                                                 direction dir) noexcept {
  if (capacity >= 0 && live >= capacity) {
    ++refused;
    return std::unexpected(machine::dma_error::exhausted);
  }
  const auto r = machine::dma_range(buffer);
  for (const auto& [bus, e] : held)
    if (e.host == r.data())
      ++mismatched; // mapped twice
  const auto page = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(r.data()) & 0xfff);
  const std::uint32_t bus = next + page;
  next += static_cast<std::uint32_t>((r.size() + page + 0x1fff) & ~std::size_t{0xfff});
  entry& e = held.emplace(bus, entry{r.data(), r.size(), dir, {}}).first->second;
  if (bounce && dir == direction::from_device)
    e.copy.assign(r.size(), std::byte{0xd3});
  else if (bounce)
    e.copy.assign(r.begin(), r.end());
  ++live;
  return dma_addr{bus};
}

inline void host_dma::unmap(const lease& buffer, direction dir) noexcept {
  const auto r = machine::dma_range(buffer);
  auto it = held.begin();
  while (it != held.end() && it->second.host != r.data())
    ++it;
  if (it == held.end() || it->second.dir != dir || it->second.size != r.size())
    ++mismatched;
  if (it != held.end()) {
    if (dir != direction::to_device)
      std::copy(it->second.copy.begin(), it->second.copy.end(), it->second.host);
    held.erase(it);
  }
  --live;
}

inline std::expected<dma_addr, machine::dma_error>
host_dma::map_static(std::span<const std::byte>) noexcept {
  return std::unexpected(machine::dma_error::unaddressable); // the driver uses none
}

inline std::byte* host_dma::resolve(std::uint32_t bus, std::size_t size, direction dir) noexcept {
  auto it = held.upper_bound(bus);
  if (it == held.begin())
    return nullptr;
  --it;
  entry& e = it->second;
  const std::uint64_t off = bus - it->first;
  if (off + size > e.size || (e.dir != dir && e.dir != direction::both))
    return nullptr;
  return (e.copy.empty() ? e.host : e.copy.data()) + off;
}

inline void sim_dwc2::attach(usb::testing::function* device) {
  f_ = device;
  if (hprt_ & bits::hprt0_pwr)
    hprt_ |= bits::hprt0_connsts | bits::hprt0_conndet;
}

inline void sim_dwc2::detach() {
  f_ = nullptr;
  hprt_ = (hprt_ & ~std::uint64_t{bits::hprt0_connsts | bits::hprt0_ena}) | bits::hprt0_conndet |
          bits::hprt0_enachg;
}

inline bool sim_dwc2::irq() const noexcept {
  return (s.peek(dwc2::reg::gahbcfg::offset) & bits::gahbcfg_glbl_intr_en) &&
         (gintsts() & s.peek(dwc2::reg::gintmsk::offset)) != 0;
}

inline bool sim_dwc2::enabled(unsigned channel) const noexcept {
  return (hcchar_[channel] & bits::hcchar_chena) != 0;
}

inline bool sim_dwc2::step() {
  s.poke(dwc2::reg::hfnum::offset, ++microframe & bits::hfnum_mask);
  s.raise(dwc2::reg::gintsts::offset, bits::gintsts_sof);
  bool any = (s.peek(dwc2::reg::gintmsk::offset) & bits::gintsts_sof) != 0;
  for (auto& held : tt.frames)
    if (microframe - held.second.started > 4)
      drop(held.second);
  unsigned on = 0;
  for (unsigned c = 0; c < channels; ++c)
    on += enabled(c);
  max_enabled = std::max(max_enabled, on);
  for (unsigned c = 0; c < channels; ++c)
    if (enabled(c) && !(frozen & (1u << c)))
      any |= (s.peek(at(c, dwc2::reg::hcsplt)) & bits::hcsplt_spltena) != 0 ? step_split(c)
             : needs_split(c)                                               ? refuse_whole(c)
                                                                            : step_channel(c);
  return any;
}

inline std::uint64_t sim_dwc2::gintsts() const noexcept {
  std::uint64_t v = s.peek(dwc2::reg::gintsts::offset);
  if ((s.peek(dwc2::reg::gusbcfg::offset) & bits::gusbcfg_force_host) && !o_.mode_sticks)
    v |= bits::gintsts_curmode_host;
  if (haint() & s.peek(dwc2::reg::haintmsk::offset))
    v |= bits::gintsts_hchint;
  if (hprt_ & (bits::hprt0_conndet | bits::hprt0_enachg | bits::hprt0_ovrcurrchg))
    v |= bits::gintsts_prtint;
  return v;
}

inline std::uint32_t sim_dwc2::haint() const noexcept {
  std::uint32_t v = 0;
  for (unsigned c = 0; c < channels; ++c)
    if (s.peek(at(c, dwc2::reg::hcint)) & s.peek(at(c, dwc2::reg::hcintmsk)))
      v |= 1u << c;
  return v;
}

inline void sim_dwc2::declare() {
  using namespace dwc2::reg;
  s.add<gotgctl>();
  s.add<gahbcfg>();
  s.add<gusbcfg>();
  s.add<grstctl>(
      bits::grstctl_ahbidle,
      [](void* ctx, space::slot& sl) noexcept -> std::uint64_t {
        auto* m = static_cast<sim_dwc2*>(ctx);
        const std::uint64_t v = sl.value | bits::grstctl_ahbidle;
        if (!m->o_.reset_sticks)
          sl.value &=
              ~std::uint64_t{bits::grstctl_csftrst | bits::grstctl_txfflsh | bits::grstctl_rxfflsh};
        return v;
      },
      [](void* ctx, space::slot&, std::uint64_t w) noexcept {
        if (w & bits::grstctl_csftrst)
          static_cast<sim_dwc2*>(ctx)->soft_reset();
      },
      this);
  // Mixed: the event bits clear when written 1 (w1c here), the summary bits are derived.
  s.add(
      gintsts::offset, 4, regs::access::w1c, 0,
      [](void* ctx, space::slot&) noexcept -> std::uint64_t {
        return static_cast<sim_dwc2*>(ctx)->gintsts();
      },
      nullptr, this);
  s.add<gintmsk>();
  s.add<grxfsiz>(1024);
  s.add<gnptxfsiz>(1024u << 16);
  s.add<gsnpsid>(o_.snpsid);
  s.add<ghwcfg2>((o_.external_dma ? 1u : 2u) << bits::ghwcfg2_arch_shift |
                 (channels - 1) << bits::ghwcfg2_channels_shift);
  s.add<ghwcfg3>(4080u << bits::ghwcfg3_fifo_depth_shift);
  s.add<hptxfsiz>();
  s.add<hcfg>();
  s.add<hfnum>(0x3fff);
  s.add<dwc2::reg::haint>(
      0,
      [](void* ctx, space::slot&) noexcept -> std::uint64_t {
        return static_cast<sim_dwc2*>(ctx)->haint();
      },
      nullptr, this);
  s.add<haintmsk>();
  // HPRT0 and HCCHAR keep their state in the model (hprt_, hcchar_): a write's effect
  // depends on the value before it.
  s.add<hprt0>(
      0,
      [](void* ctx, space::slot&) noexcept -> std::uint64_t {
        return static_cast<sim_dwc2*>(ctx)->hprt_;
      },
      [](void* ctx, space::slot&, std::uint64_t w) noexcept {
        static_cast<sim_dwc2*>(ctx)->write_port(w);
      },
      this);
  s.add<pcgctl>();
  for (unsigned c = 0; c < channels; ++c) {
    s.add(
        at(c, hcchar), 4, regs::access::rw, 0,
        [](void* ctx, space::slot& sl) noexcept -> std::uint64_t {
          auto* m = static_cast<sim_dwc2*>(ctx);
          return m->hcchar_[(sl.offset - dwc2::reg::channel_base) / dwc2::reg::channel_stride];
        },
        [](void* ctx, space::slot& sl, std::uint64_t w) noexcept {
          static_cast<sim_dwc2*>(ctx)->write_hcchar(
              (sl.offset - dwc2::reg::channel_base) / dwc2::reg::channel_stride, w);
        },
        this);
    s.add(at(c, hcsplt), 4, regs::access::rw);
    s.add(at(c, hcint), 4, regs::access::w1c);
    s.add(at(c, hcintmsk), 4, regs::access::rw);
    s.add(at(c, hctsiz), 4, regs::access::rw);
    s.add(at(c, hcdma), 4, regs::access::rw);
  }
}

inline void sim_dwc2::soft_reset() {
  s.poke(dwc2::reg::gintsts::offset, 0);
  s.poke(dwc2::reg::gintmsk::offset, 0);
  s.poke(dwc2::reg::gahbcfg::offset, 0);
  s.poke(dwc2::reg::haintmsk::offset, 0);
  for (unsigned c = 0; c < channels; ++c) {
    hcchar_[c] = 0;
    for (std::uint32_t r :
         {dwc2::reg::hcint, dwc2::reg::hcintmsk, dwc2::reg::hctsiz, dwc2::reg::hcdma})
      s.poke(at(c, r), 0);
  }
}

inline void sim_dwc2::write_port(std::uint64_t w) {
  const std::uint64_t old = hprt_;
  if ((w & bits::hprt0_ena) && (w & bits::hprt0_pwr))
    violations.push_back("HPRT0 written with ENA set (disables the port)");
  std::uint64_t v = (w & ~std::uint64_t{bits::hprt0_w1c | bits::hprt0_connsts}) |
                    (old & ~w & bits::hprt0_w1c) | (old & bits::hprt0_connsts);
  if ((old & bits::hprt0_rst) && !(w & bits::hprt0_rst) && f_ != nullptr) {
    f_->bus_reset();
    v |= bits::hprt0_ena | bits::hprt0_enachg;
    v = (v & ~(std::uint64_t{bits::hprt0_spd_mask} << bits::hprt0_spd_shift)) |
        (std::uint64_t{f_->speed == usb::speed::high  ? 0u
                       : f_->speed == usb::speed::low ? 2u
                                                      : 1u}
         << bits::hprt0_spd_shift);
    toggles_.clear();
    again_.clear();
    control_.clear();
  }
  if (w & bits::hprt0_rst)
    v &= ~std::uint64_t{bits::hprt0_ena};
  if (!(w & bits::hprt0_pwr))                 // nothing is seen on a port without power
    v &= ~std::uint64_t{bits::hprt0_connsts}; // ENA stays, if the driver does not clear it
  else if (!(old & bits::hprt0_pwr) && f_ != nullptr)
    v |= bits::hprt0_connsts | bits::hprt0_conndet;
  hprt_ = v;
}

inline void sim_dwc2::write_hcchar(unsigned c, std::uint64_t w) {
  const bool was_on = (hcchar_[c] & bits::hcchar_chena) != 0;
  if ((w & bits::hcchar_chdis) && was_on) {
    if (never_halt || (frozen & (1u << c)))
      return;
    // The core may finish the transfer it is in before it sees the disable: up to
    // `finish_on_disable` packets move first, and a transfer that completes in them
    // halts with XFERCOMPL as it would have on its own.
    for (unsigned i = 0; i < finish_on_disable && enabled(c); ++i)
      step_channel(c);
    if (!enabled(c))
      return;
    ++halts_by_disable;
    hcchar_[c] = w & ~std::uint64_t{bits::hcchar_chena | bits::hcchar_chdis};
    s.raise(at(c, dwc2::reg::hcint), bits::hcint_chhltd);
    return;
  }
  if (w & bits::hcchar_chdis) { // undefined on the core: it may start the channel
    violations.push_back("CHDIS written on a channel that was not enabled");
    return;
  }
  hcchar_[c] = w;
  if (!(w & bits::hcchar_chena))
    return;
  if (was_on)
    violations.push_back("a channel enabled again while it ran");
#if defined(VTR_BARRIER_TRACE)
  if (!ordering_.ordered()) // decision 0095
    violations.push_back("a channel enabled with no dma_wmb since the last one");
#endif
  const auto tsiz = static_cast<std::uint32_t>(s.peek(at(c, dwc2::reg::hctsiz)));
  if ((w & 0x7ff) == 0 || ((tsiz >> bits::hctsiz_pktcnt_shift) & bits::hctsiz_pktcnt_mask) == 0)
    violations.push_back("a channel enabled with no packets or packet size 0");
  if ((s.peek(dwc2::reg::gahbcfg::offset) & bits::gahbcfg_dma_en) == 0)
    violations.push_back("a channel enabled without DMA");
  if (s.peek(at(c, dwc2::reg::hcdma)) % 4 != 0)
    violations.push_back("HCDMA not 4-byte aligned");
}

inline std::optional<tt_route> sim_dwc2::route_of(unsigned c) {
  if ((hprt_ & bits::hprt0_ena) == 0 || f_ == nullptr)
    return std::nullopt;
  return route_to(*f_, (hcchar_[c] >> bits::hcchar_devaddr_shift) & 0x7f);
}

inline bool sim_dwc2::refuse_whole(unsigned c) {
  violations.push_back("a device behind a TT addressed without a split");
  halt(c, bits::hcint_xacterr);
  return true;
}

inline usb::testing::reply sim_dwc2::take_in(usb::testing::function& f, const endpoint_key& from,
                                             std::size_t max, usb::testing::bytes& data) {
  auto r = usb::testing::reply::ack;
  if (const auto held = again_.find(from); held != again_.end()) {
    data = std::move(held->second);
    again_.erase(held);
  } else {
    r = f.in(from.endpoint, max, data);
  }
  if (r != usb::testing::reply::ack)
    return r;
  if (miss_acks > 0) {
    --miss_acks;
    again_[from] = data;
  } else {
    bool& toggle = toggles_[from];
    toggle = !toggle;
  }
  return r;
}

inline usb::testing::reply sim_dwc2::lose_in(const tt_model::packet& k, std::size_t max) {
  usb::testing::bytes data;
  usb::testing::function* f = f_ != nullptr ? f_->find(k.address) : nullptr;
  return f != nullptr ? take_in(*f, {k.address, k.endpoint, true}, max, data)
                      : usb::testing::reply::error;
}

inline void sim_dwc2::drop(tt_model::packet& k) {
  if (k.dropped)
    return;
  k.dropped = true;
  ++tt.expired;
  if (k.in)
    lose_in(k, k.room);
}

inline void sim_dwc2::split_packet(unsigned c, const tt_model::packet& k) {
  // The TT itself sends a bulk or control packet again after an error, three times in all, and then
  // answers STALL (11.17.1).
  const auto type = static_cast<usb::transfer_type>((hcchar_[c] >> bits::hcchar_eptype_shift) & 3);
  if (type != usb::transfer_type::interrupt) {
    const unsigned failed = std::min(xacterr_next, 3u);
    xacterr_next -= failed;
    if (failed == 3)
      return halt(c, bits::hcint_stall);
  }
  control_state& cs = control_[k.address];
  const bool data_stage = !cs.data_done;
  const std::size_t before = cs.sent;
  if (k.in && k.endpoint == 0 && (cs.data_done || cs.setup.length == 0)) {
    // A status IN split asks for a packet, as every IN split does; the device sends none.
    const std::uint64_t room =
        s.peek(at(c, dwc2::reg::hctsiz)) & std::uint64_t{bits::hctsiz_xfersize_mask};
    s.poke(at(c, dwc2::reg::hctsiz), s.peek(at(c, dwc2::reg::hctsiz)) - room);
    step_channel(c);
    s.poke(at(c, dwc2::reg::hctsiz), s.peek(at(c, dwc2::reg::hctsiz)) + room);
    return;
  }
  step_channel(c);
  if (k.endpoint != 0 || !data_stage || !cs.data_done || cs.setup.length == 0)
    return;
  cs.data_done = k.in ? cs.sent - before < (hcchar_[c] & 0x7ff) || cs.sent >= cs.setup.length
                      : cs.out.size() >= cs.setup.length;
}

inline bool sim_dwc2::step_split(unsigned c) {
  const auto hc = static_cast<std::uint32_t>(hcchar_[c]);
  const auto splt = static_cast<std::uint32_t>(s.peek(at(c, dwc2::reg::hcsplt)));
  const auto tsiz = static_cast<std::uint32_t>(s.peek(at(c, dwc2::reg::hctsiz)));
  const bool in = (hc & bits::hcchar_epdir_in) != 0;
  const bool periodic = static_cast<usb::transfer_type>((hc >> bits::hcchar_eptype_shift) & 3) ==
                        usb::transfer_type::interrupt;
  if (periodic && ((hc & bits::hcchar_oddfrm) != 0) != ((microframe & 1) != 0))
    return true;
  const auto way = route_of(c);
  if (!way) {
    halt(c, bits::hcint_xacterr);
    return true;
  }
  const tt_route named{static_cast<std::uint8_t>((splt >> bits::hcsplt_hubaddr_shift) & 0x7f),
                       static_cast<std::uint8_t>(splt & 0x7f)};
  if (*way != named)
    violations.push_back("a split that names another hub or port than the device's");
  if (((tsiz >> bits::hctsiz_pktcnt_shift) & bits::hctsiz_pktcnt_mask) != 1 ||
      (tsiz & bits::hctsiz_xfersize_mask) > (hc & 0x7ff) ||
      (splt & bits::hcsplt_xactpos_all) != bits::hcsplt_xactpos_all)
    violations.push_back("a split of more than one whole packet");
  tt_model::packet k{static_cast<std::uint8_t>((hc >> bits::hcchar_devaddr_shift) & 0x7f),
                     static_cast<std::uint8_t>((hc >> bits::hcchar_epnum_shift) & 0xf), in,
                     microframe, 0};
  if ((splt & bits::hcsplt_compsplt) != 0)
    complete_split(c, k, way->hub, periodic, tsiz);
  else
    start_split(c, k, way->hub, periodic, tsiz);
  return true;
}

inline void sim_dwc2::start_split(unsigned c, tt_model::packet k, std::uint8_t hub, bool periodic,
                                  std::uint32_t tsiz) {
  ++tt.starts;
  if (tt.lose_starts > 0) {
    --tt.lose_starts;
    halt(c, bits::hcint_xacterr);
    return;
  }
  if (periodic && tt.skip_starts > 0) {
    --tt.skip_starts;
    halt(c, bits::hcint_frmovrun);
    return;
  }
  const std::pair place{k.address, k.endpoint};
  if (periodic) {
    if ((microframe & 7) > 3)
      violations.push_back("an interrupt start split whose frame ends before its answer");
    if (const auto old = tt.frames.find(place); old != tt.frames.end())
      drop(old->second); // the device is asked anew
  } else if (const auto held = tt.buffer.find(hub);
             tt.refuse_starts > 0 || (held != tt.buffer.end() && !(held->second == k))) {
    tt.refuse_starts -= tt.refuse_starts > 0;
    ++tt.start_naks;
    halt(c, bits::hcint_nak);
    return;
  } else if (held != tt.buffer.end()) {
    acknowledge_start(c);
    return;
  }
  if (!k.in) { // the device's answer now; the core sees it at the complete split
    const auto dma = s.peek(at(c, dwc2::reg::hcdma));
    capture_ = &k.outcome;
    split_packet(c, k);
    capture_ = nullptr;
    if (k.outcome == 0)
      k.outcome = bits::hcint_nak;
    s.poke(at(c, dwc2::reg::hctsiz), tsiz);
    s.poke(at(c, dwc2::reg::hcdma), dma);
  }
  if (periodic) {
    k.room = hcchar_[c] & 0x7ff;
    tt.run_periodic(k, hub, (hcchar_[c] & bits::hcchar_lspddev) != 0, k.room);
    tt.frames[place] = k;
  } else {
    tt.buffer[hub] = k;
  }
  acknowledge_start(c);
}

inline void sim_dwc2::acknowledge_start(unsigned c) {
  const bool lost = tt.lose_acks > 0;
  tt.lose_acks -= lost;
  const bool overran = !lost && tt.overrun_acks > 0;
  tt.overrun_acks -= overran;
  halt(c, lost ? bits::hcint_xacterr : overran ? bits::hcint_frmovrun : bits::hcint_ack);
}

inline void sim_dwc2::complete_split(unsigned c, const tt_model::packet& k, std::uint8_t hub,
                                     bool periodic, std::uint32_t tsiz) {
  ++tt.completes;
  if (!k.in && (tsiz & bits::hctsiz_xfersize_mask) != 0)
    violations.push_back("a complete split of an OUT with data");
  const std::pair place{k.address, k.endpoint};
  if (tt.lose_completes > 0) {
    --tt.lose_completes;
    if (const auto told = tt.frames.find(place); periodic && k.in && told != tt.frames.end())
      drop(told->second); // the hub has answered, and forgets it
    halt(c, bits::hcint_xacterr);
    return;
  }
  const auto held = tt.buffer.find(hub);
  const bool there =
      periodic ? tt.frames.contains(place) : held != tt.buffer.end() && held->second == k;
  if (!there) {
    violations.push_back("a complete split of a packet the TT does not have");
    halt(c, bits::hcint_xacterr);
    return;
  }
  const tt_model::packet mine = periodic ? tt.frames[place] : held->second;
  const std::uint32_t apart = microframe - mine.started;
  if (periodic && apart < 2)
    violations.push_back("an interrupt complete split before its answer can be there");
  if (tt.never || (periodic ? apart <= 4 && microframe < mine.ready : apart <= tt.slow)) {
    ++tt.nyets;
    halt(c, bits::hcint_nyet);
    return;
  }
  if (mine.dropped) {
    ++tt.nyets;
    tt.frames.erase(place);
    halt(c, bits::hcint_nyet);
    return;
  }
  if (periodic)
    tt.frames.erase(place);
  else
    tt.buffer.erase(held);
  if (!k.in) {
    if (mine.outcome & bits::hcint_xfercompl)
      s.poke(at(c, dwc2::reg::hctsiz),
             tsiz & ~(bits::hctsiz_pktcnt_mask << bits::hctsiz_pktcnt_shift));
    halt(c, mine.outcome);
    return;
  }
  const bool device_at_data1 = toggles_[endpoint_key{k.address, k.endpoint, true}];
  if (k.endpoint != 0 && ((tsiz >> bits::hctsiz_pid_shift) & 3) !=
                             (device_at_data1 ? bits::pid_data1 : bits::pid_data0)) {
    switch (lose_in(k, hcchar_[c] & 0x7ff)) {
    case usb::testing::reply::ack: // of a packet the core does not want
      ++repeats;
      halt(c, bits::hcint_datatglerr);
      return;
    case usb::testing::reply::nak:
      halt(c, bits::hcint_nak);
      return;
    default:
      halt(c, bits::hcint_stall);
      return;
    }
  }
  split_packet(c, k);
  if (enabled(c)) // step_channel's NAK on a bulk endpoint, which the core would retry
    halt(c, bits::hcint_nak);
}

inline void sim_dwc2::halt(unsigned c, std::uint32_t why) {
  if (capture_ != nullptr) {
    *capture_ = why;
    return;
  }
  hcchar_[c] &= ~std::uint64_t{bits::hcchar_chena};
  s.raise(at(c, dwc2::reg::hcint), why | bits::hcint_chhltd);
}

inline bool sim_dwc2::refuse_control(unsigned c) {
  constexpr std::uint64_t who = std::uint64_t{0x7f} << bits::hcchar_devaddr_shift |
                                std::uint64_t{0xf} << bits::hcchar_epnum_shift;
  for (unsigned o = 0; o < c; ++o)
    if (enabled(o) && ((hcchar_[o] ^ hcchar_[c]) & who) == 0)
      violations.push_back("two requests at once to one endpoint 0");
  ++naks;
  return false;
}

inline bool sim_dwc2::refuse_stage(unsigned c, usb::testing::reply answer) {
  if (answer == usb::testing::reply::nak)
    return refuse_control(c);
  const bool split = (s.peek(at(c, dwc2::reg::hcsplt)) & bits::hcsplt_spltena) != 0;
  halt(c, split || answer == usb::testing::reply::stall ? bits::hcint_stall : bits::hcint_xacterr);
  return true;
}

inline void sim_dwc2::apply_request(std::uint8_t addr, const usb::setup_packet& request) {
  // CLEAR_FEATURE(ENDPOINT_HALT) restarts the endpoint at DATA0 (9.4.5), SET_CONFIGURATION all of
  // them (9.1.1.5).
  if (request.request == usb::request::clear_feature &&
      request.request_type == usb::request_type::to_endpoint &&
      request.value == usb::feature_endpoint_halt && !keeps_toggles)
    toggles_[endpoint_key{addr, static_cast<std::uint8_t>(request.index & 0xf),
                          (request.index & 0x80) != 0}] = false;
  const auto forget = [this](auto gone) {
    std::erase_if(again_, [&](const auto& kept) { return gone(kept.first.address); });
    if (!keeps_toggles)
      std::erase_if(toggles_, [&](const auto& kept) { return gone(kept.first.address); });
  };
  if (request.request == usb::request::set_configuration &&
      request.request_type == usb::request_type::to_device)
    forget([&](std::uint8_t address) { return address == addr; });
  // A hub resets the device on a port, with all that is behind it: nobody has their addresses now.
  if (request.request == usb::request::set_feature &&
      request.request_type == (usb::request_type::class_ | usb::request_type::to_other) &&
      request.value == usb::hub_feature::port_reset) {
    const auto absent = [&](std::uint8_t address) { return f_->find(address) == nullptr; };
    forget(absent);
    std::erase_if(tt.frames, [&](const auto& held) { return absent(held.first.first); });
  }
  if (request.request == usb::request_clear_tt_buffer &&
      request.request_type == (usb::request_type::class_ | usb::request_type::to_other))
    tt.clear(addr, request.value);
}

inline void sim_dwc2::store(std::byte* to, const std::byte* from, std::size_t n) {
  if (o_.bcm2835_bus && (s.peek(dwc2::reg::gahbcfg::offset) & bits::gahbcfg_bcm2835_wait) == 0)
    return;
  std::memcpy(to, from, n);
}

inline bool sim_dwc2::refuse_repeat(unsigned c, usb::testing::function& f, const endpoint_key& from,
                                    std::size_t max) {
  usb::testing::bytes data;
  (void)take_in(f, from, max, data);
  ++repeats;
  halt(c, bits::hcint_datatglerr);
  return true;
}

inline bool sim_dwc2::step_channel(unsigned c) {
  const auto hc = static_cast<std::uint32_t>(hcchar_[c]);
  std::uint32_t tsiz = static_cast<std::uint32_t>(s.peek(at(c, dwc2::reg::hctsiz)));
  std::uint32_t dma = static_cast<std::uint32_t>(s.peek(at(c, dwc2::reg::hcdma)));
  const std::uint16_t mps = hc & 0x7ff;
  const std::uint8_t ep = (hc >> bits::hcchar_epnum_shift) & 0xf;
  const bool in = (hc & bits::hcchar_epdir_in) != 0;
  const auto type = static_cast<usb::transfer_type>((hc >> bits::hcchar_eptype_shift) & 3);
  const std::uint8_t addr = (hc >> bits::hcchar_devaddr_shift) & 0x7f;
  std::uint32_t size = tsiz & bits::hctsiz_xfersize_mask;
  std::uint32_t pkts = (tsiz >> bits::hctsiz_pktcnt_shift) & bits::hctsiz_pktcnt_mask;
  const std::uint32_t pid = (tsiz >> bits::hctsiz_pid_shift) & 3;
  const bool port_on = (hprt_ & bits::hprt0_ena) != 0;
  usb::testing::function* f = port_on && f_ != nullptr ? f_->find(addr) : nullptr;
  // Enabled without a packet (recorded then), or parked while it ran; or nobody answers, which is
  // a transaction error after the core's retries.
  if (mps == 0 || pkts == 0 || f == nullptr) {
    halt(c, bits::hcint_xacterr);
    return true;
  }
  // A low-speed device only hears packets the core sends at low speed (HCCHAR.LSPDDEV).
  if ((f->speed == usb::speed::low) != ((hc & bits::hcchar_lspddev) != 0)) {
    violations.push_back("HCCHAR.LSPDDEV does not match the device's speed");
    halt(c, bits::hcint_xacterr);
    return true;
  }
  ++packets;
  if (xacterr_next > 0) {
    --xacterr_next;
    halt(c, bits::hcint_xacterr);
    return true;
  }
  const auto dir_in = machine::dma_direction::from_device,
             dir_out = machine::dma_direction::to_device;
  std::byte* mem = nullptr;
  auto covers = [&](std::size_t n, machine::dma_direction d) {
    mem = dma_->resolve(dma, n, d);
    return mem != nullptr;
  };
  auto advance = [&](std::uint32_t n, bool flip) {
    size -= std::min(size, n);
    --pkts;
    dma += n;
    s.poke(at(c, dwc2::reg::hctsiz), (size & bits::hctsiz_xfersize_mask) |
                                         (pkts << bits::hctsiz_pktcnt_shift) |
                                         ((flip ? pid ^ 2u : pid) << bits::hctsiz_pid_shift));
    s.poke(at(c, dwc2::reg::hcdma), dma);
  };
  control_state& cs = control_[addr];
  if (ep == 0 && busy_control != 0 && addr == busy_control)
    return refuse_control(c);
  if (pid == bits::pid_setup) {
    if (type != usb::transfer_type::control || in || size != 8) {
      violations.push_back("a SETUP stage that is not 8 bytes OUT on a control endpoint");
      halt(c, bits::hcint_xacterr);
      return true;
    }
    if (!covers(8, dir_out)) {
      violations.push_back("SETUP read from memory not mapped to the device");
      halt(c, bits::hcint_ahberr);
      return true;
    }
    cs = control_state{};
    cs.setup = usb::setup_packet::decode(std::span<const std::byte, 8>(mem, 8));
    if (cs.setup.in())
      cs.answer = f->control(cs.setup, {}, cs.response);
    advance(8, false);
    halt(c, bits::hcint_xfercompl);
    return true;
  }
  if (type == usb::transfer_type::control) {
    if (cs.setup.length == 0)
      cs.data_done = true;
    // The data stage starts at DATA1 and alternates; the status stage is DATA1.
    if (pid != (cs.data_done || cs.toggle ? bits::pid_data1 : bits::pid_data0))
      violations.push_back("a control data or status packet with the wrong PID");
    if (cs.data_done) { // the status stage: no data, opposite to the data stage
      if (size != 0 || in != (cs.setup.length == 0 || !cs.setup.in()))
        violations.push_back("a control status stage of the wrong direction or size");
      if (cs.answer == usb::testing::reply::nak)
        cs.answer = f->control(cs.setup, cs.out, cs.response);
      if (cs.answer != usb::testing::reply::ack)
        return refuse_stage(c, cs.answer);
      f->after_status();
      apply_request(addr, cs.setup);
      advance(0, true);
      halt(c, bits::hcint_xfercompl);
      return true;
    }
    if (cs.setup.in()) {
      if (cs.answer == usb::testing::reply::nak)
        cs.answer = f->control(cs.setup, {}, cs.response);
      if (cs.answer != usb::testing::reply::ack)
        return refuse_stage(c, cs.answer);
    }
    if (in != cs.setup.in())
      violations.push_back("a control data stage of the wrong direction");
    if (in) {
      const std::size_t avail = ignore_wlength
                                    ? cs.response.size()
                                    : std::min<std::size_t>(cs.response.size(), cs.setup.length);
      const std::size_t n = std::min<std::size_t>({mps, avail - std::min(avail, cs.sent)});
      if (n > size) {
        halt(c, bits::hcint_bblerr);
        return true;
      }
      if (n > 0 && !covers(n, dir_in)) {
        violations.push_back("control data written to memory not mapped from the device");
        halt(c, bits::hcint_ahberr);
        return true;
      }
      if (n > 0)
        store(mem, cs.response.data() + cs.sent, n);
      cs.sent += n;
      cs.toggle = !cs.toggle;
      advance(static_cast<std::uint32_t>(n), true);
      if (n < mps || size == 0 || pkts == 0) {
        cs.data_done = true;
        halt(c, bits::hcint_xfercompl);
      }
      return true;
    }
    const std::size_t n = std::min<std::size_t>(mps, size);
    if (n > 0 && !covers(n, dir_out)) {
      violations.push_back("control data read from memory not mapped to the device");
      halt(c, bits::hcint_ahberr);
      return true;
    }
    if (n > 0)
      cs.out.insert(cs.out.end(), mem, mem + n);
    cs.toggle = !cs.toggle;
    advance(static_cast<std::uint32_t>(n), true);
    if (size == 0 || pkts == 0) {
      cs.data_done = true;
      halt(c, bits::hcint_xfercompl);
    }
    return true;
  }
  // Bulk and interrupt: the device checks the PID against its toggle.
  const endpoint_key key{addr, ep, in};
  bool& toggle = toggles_[key];
  const std::uint32_t want = toggle ? bits::pid_data1 : bits::pid_data0;
  usb::testing::bytes data;
  if (pid != want && in && again_.contains(key))
    return refuse_repeat(c, *f, key, mps);
  if (pid != want)
    ++toggle_mismatches;
  if (in) {
    const auto r = take_in(*f, key, mps, data);
    if (r == usb::testing::reply::nak) {
      ++naks;
      if (type == usb::transfer_type::interrupt) {
        halt(c, bits::hcint_nak);
        return true;
      }
      return false;
    }
    if (r != usb::testing::reply::ack) {
      halt(c, r == usb::testing::reply::stall ? bits::hcint_stall : bits::hcint_xacterr);
      return true;
    }
    if (data.size() > mps || data.size() > size) {
      halt(c, bits::hcint_bblerr);
      return true;
    }
    if (!data.empty() && !covers(data.size(), dir_in)) {
      violations.push_back("IN data written to memory not mapped from the device");
      halt(c, bits::hcint_ahberr);
      return true;
    }
    if (!data.empty())
      store(mem, data.data(), data.size());
    advance(static_cast<std::uint32_t>(data.size()), true);
    if (data.size() < mps || size == 0 || pkts == 0)
      halt(c, bits::hcint_xfercompl);
    return true;
  }
  const std::size_t n = std::min<std::size_t>(mps, size);
  if (n > 0 && !covers(n, dir_out)) {
    violations.push_back("OUT data read from memory not mapped to the device");
    halt(c, bits::hcint_ahberr);
    return true;
  }
  const auto r =
      f->out(ep, n > 0 ? std::span<const std::byte>(mem, n) : std::span<const std::byte>{});
  if (r == usb::testing::reply::nak) {
    ++naks;
    return false;
  }
  if (r != usb::testing::reply::ack) {
    halt(c, r == usb::testing::reply::stall ? bits::hcint_stall : bits::hcint_xacterr);
    return true;
  }
  toggle = !toggle;
  advance(static_cast<std::uint32_t>(n), true);
  if (size == 0 || pkts == 0)
    halt(c, bits::hcint_xfercompl);
  return true;
}

} // namespace vtr::dwc2::testing
