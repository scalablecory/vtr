// The bodies of dwc2::host's member functions (vtr/dwc2/dwc2.hpp, which declares them
// with their contracts). Part of dwc2.hpp, which includes it at its end; included first,
// it includes dwc2.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/dwc2/dwc2.hpp> // IWYU pragma: keep

namespace vtr::dwc2 {

template <regs::bus B, machine::dma_domain Dma>
std::expected<void, init_error> host<B, Dma>::init(B bus, Dma& dma, std::uint32_t burst) noexcept {
  shutdown();
  r_ = regs::block<B>(bus);
  dma_ = &dma;
  const std::uint32_t id = r_.template read<reg::gsnpsid>().raw() & bits::snpsid_mask;
  if (id != bits::snpsid_otg2 && id != bits::snpsid_otg3)
    return std::unexpected(init_error::no_device);
  const std::uint32_t hw2 = r_.template read<reg::ghwcfg2>().raw();
  if (((hw2 >> bits::ghwcfg2_arch_shift) & bits::ghwcfg2_arch_mask) !=
      bits::ghwcfg2_arch_internal_dma)
    return std::unexpected(init_error::unsupported);
  channels_ = std::min<unsigned>(
      ((hw2 >> bits::ghwcfg2_channels_shift) & bits::ghwcfg2_channels_mask) + 1, max_channels);

  r_.template write<reg::gahbcfg>(0); // interrupts and DMA off
  if (!wait_set(bits::grstctl_ahbidle))
    return std::unexpected(init_error::reset_timeout);
  r_.template write<reg::grstctl>(bits::grstctl_csftrst);
  if (!wait_clear(bits::grstctl_csftrst) || !wait_set(bits::grstctl_ahbidle))
    return std::unexpected(init_error::reset_timeout);
  r_.template write<reg::pcgctl>(0); // PHY clock running
  r_.template write<reg::gusbcfg>(
      (r_.template read<reg::gusbcfg>().raw() & ~bits::gusbcfg_force_device) |
      bits::gusbcfg_force_host);
  bool host_mode = false;
  for (std::uint32_t i = 0; i < reset_polls && !host_mode; ++i)
    host_mode = (r_.template read<reg::gintsts>().raw() & bits::gintsts_curmode_host) != 0;
  if (!host_mode)
    return std::unexpected(init_error::mode_timeout);
  r_.template write<reg::hcfg>(0); // FS/LS PHY clock select 0: a UTMI+ PHY (the BCM283x's)

  // FIFOs, in 32-bit words, inside the core's FIFO RAM (GHWCFG3.DFIFO_DEPTH).
  constexpr std::uint32_t rx = 512, np = 256, per = 256;
  const std::uint32_t depth =
      r_.template read<reg::ghwcfg3>().raw() >> bits::ghwcfg3_fifo_depth_shift;
  if (depth >= rx + np + per) {
    r_.template write<reg::grxfsiz>(rx);
    r_.template write<reg::gnptxfsiz>((np << 16) | rx);
    r_.template write<reg::hptxfsiz>((per << 16) | (rx + np));
  }
  r_.template write<reg::grstctl>(bits::grstctl_txfflsh | bits::grstctl_txfnum_all);
  if (!wait_clear(bits::grstctl_txfflsh))
    return std::unexpected(init_error::reset_timeout);
  r_.template write<reg::grstctl>(bits::grstctl_rxfflsh);
  if (!wait_clear(bits::grstctl_rxfflsh))
    return std::unexpected(init_error::reset_timeout);

  for (unsigned c = 0; c < channels_; ++c) {
    write_ch(c, reg::hcintmsk, 0);
    write_ch(c, reg::hcint, bits::hcint_all);
  }
  // The channels' own buffers, mapped once to check the domain reaches them; each stage
  // maps them again (with cache maintenance) while the device uses them.
  for (unsigned c = 0; c < channels_; ++c) {
    lease probe = lease::borrow(std::span<std::byte>(bufs_[c].small));
    const auto a = dma.map(probe, machine::dma_direction::both);
    if (!a || a->value % 4 != 0 || a->value + bounce_bytes + small_bytes > 0xffffffffull) {
      if (a)
        dma.unmap(probe, machine::dma_direction::both);
      return std::unexpected(init_error::no_memory);
    }
    dma.unmap(probe, machine::dma_direction::both);
  }
  r_.template write<reg::haintmsk>(0);
  r_.template write<reg::gintsts>(~bits::gintsts_curmode_host); // clear what is pending
  r_.template write<reg::gintmsk>(bits::gintsts_hchint | bits::gintsts_prtint);
  r_.template write<reg::gahbcfg>(bits::gahbcfg_dma_en | burst | bits::gahbcfg_glbl_intr_en);
  write_port(bits::hprt0_pwr);
  for (auto& ch : ch_)
    ch = {};
  wedged_ = 0; // the soft reset stopped every channel
  if constexpr (translates_transactions) {
    split_.channels = {};
    split_.on_sof = split_.clearing = false;
    split_forget();
  }
  ready_ = true;
  return {};
}

template <regs::bus B, machine::dma_domain Dma>
unsigned host<B, Dma>::running() const noexcept {
  unsigned n = 0;
  for (unsigned c = 0; c < channels_; ++c)
    n += ch_[c].t != nullptr;
  return n;
}

template <regs::bus B, machine::dma_domain Dma>
usb::port_status host<B, Dma>::port() noexcept {
  if (!ready_)
    return {};
  const std::uint32_t p = r_.template read<reg::hprt0>().raw();
  usb::port_status s;
  s.connected = (p & bits::hprt0_connsts) != 0;
  s.enabled = (p & bits::hprt0_ena) != 0;
  s.overcurrent = (p & bits::hprt0_ovrcurract) != 0;
  switch ((p >> bits::hprt0_spd_shift) & bits::hprt0_spd_mask) {
  case 0:
    s.speed = usb::speed::high;
    break;
  case 2:
    s.speed = usb::speed::low;
    break;
  default:
    s.speed = usb::speed::full;
    break;
  }
  return s;
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::set_port_reset(bool on) noexcept {
  if (!ready_)
    return;
  if constexpr (translates_transactions)
    if (on)
      split_forget();
  const std::uint32_t p = r_.template read<reg::hprt0>().raw();
  write_port(on ? (p | bits::hprt0_rst) : (p & ~bits::hprt0_rst));
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::poll() noexcept {
  bool progress = false;
  if (!ready_) {
    q_.fail_pending(io::error::closed);
    return q_.deliver();
  }
  const std::uint32_t gint = r_.template read<reg::gintsts>().raw();
  if (gint & bits::gintsts_prtint)
    progress |= service_port();
  if (gint & bits::gintsts_hchint) {
    const std::uint32_t haint = r_.template read<reg::haint>().raw();
    for (unsigned c = 0; c < channels_; ++c)
      if (haint & (1u << c))
        progress |= service_channel(c);
  }
  if constexpr (translates_transactions)
    if (split_.on_sof && (gint & bits::gintsts_sof))
      progress |= split_sof();
  for (unsigned c = 0; c < channels_; ++c) {
    chan& ch = ch_[c];
    if (ch.t != nullptr && ch.t->cancel_requested && !ch.halting) {
      if constexpr (translates_transactions)
        if (splitting(c)) {
          progress |= split_cancel(c);
          continue;
        }
      halt(c);
      progress = true;
    }
  }
  for (unsigned c = 0; c < channels_; ++c) {
    if (ch_[c].t != nullptr || wedged(c))
      continue;
    usb::transfer* t = nullptr;
    if constexpr (translates_transactions) {
      if (split_clear(c)) {
        progress = true;
        continue;
      }
      t = q_.next([this](const usb::transfer& waiting) { return split_may_run(waiting); });
    } else {
      t = q_.next();
    }
    if (t == nullptr)
      break;
    progress = true;
    start(c, *t);
  }
  progress |= q_.reap_canceled();
  progress |= q_.deliver();
  return progress;
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::shutdown() noexcept {
  if (!ready_)
    return;
  for (unsigned c = 0; c < channels_; ++c) {
    if (ch_[c].t == nullptr)
      continue;
    if (!paused(c)) {
      if (!ch_[c].halting)
        halt(c);
      if (!wait_halted(c))
        ++stats_.halt_timeouts;
    }
    write_ch(c, reg::hcint, bits::hcint_all);
    end_stage(c);
    park(c);
    finish(c, std::unexpected(io::error::closed));
  }
  q_.fail_pending(io::error::closed);
  r_.template write<reg::gahbcfg>(0);
  r_.template write<reg::gintmsk>(0);
  r_.template write<reg::haintmsk>(0);
  // The port's power goes, and a 1 in ENA disables it: without that the next start can find it
  // enabled, as on QEMU, though nobody has reset the device.
  r_.template write<reg::hprt0>(bits::hprt0_ena);
  ready_ = false;
  q_.deliver();
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::wait_set(std::uint32_t bit) noexcept {
  for (std::uint32_t i = 0; i < reset_polls; ++i)
    if (r_.template read<reg::grstctl>().raw() & bit)
      return true;
  return false;
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::wait_clear(std::uint32_t bit) noexcept {
  for (std::uint32_t i = 0; i < reset_polls; ++i)
    if (!(r_.template read<reg::grstctl>().raw() & bit))
      return true;
  return false;
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::service_port() noexcept {
  const std::uint32_t p = r_.template read<reg::hprt0>().raw();
  const std::uint32_t changes =
      p & (bits::hprt0_conndet | bits::hprt0_enachg | bits::hprt0_ovrcurrchg);
  r_.template write<reg::hprt0>((p & ~bits::hprt0_w1c) | changes);
  ++stats_.port_changes;
  if ((p & bits::hprt0_connsts) && (p & bits::hprt0_ena))
    return true;
  for (unsigned c = 0; c < channels_; ++c) {
    if (ch_[c].t == nullptr)
      continue;
    if constexpr (translates_transactions)
      if (paused(c)) {
        split_drop(c, io::error::not_connected);
        continue;
      }
    if (!ch_[c].halting) {
      ch_[c].lost = true;
      halt(c);
    }
    if (wait_halted(c))
      continue;
    ++stats_.halt_timeouts;
    ++(ch_[c].lost ? stats_.port_losses : stats_.cancels);
    const bool lost = ch_[c].lost;
    end_stage(c);
    park(c);
    wedged_ |= 1u << c; // not reused while it still reads enabled
    finish(c, std::unexpected(lost ? io::error::not_connected : io::error::canceled));
  }
  return true;
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::wedged(unsigned c) noexcept {
  if (!(wedged_ & (1u << c)))
    return false;
  if (read_ch(c, reg::hcchar) & bits::hcchar_chena)
    return true;
  wedged_ &= ~(1u << c);
  return false;
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::wait_halted(unsigned c) noexcept {
  for (std::uint32_t i = 0; i < halt_polls; ++i)
    if (read_ch(c, reg::hcint) & bits::hcint_chhltd)
      return true;
  return false;
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::halt(unsigned c) noexcept {
  ch_[c].halting = true;
  const std::uint32_t v = read_ch(c, reg::hcchar);
  if (v & bits::hcchar_chena)
    write_ch(c, reg::hcchar, v | bits::hcchar_chdis | bits::hcchar_chena);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::start(unsigned c, usb::transfer& t) noexcept {
  chan& ch = ch_[c];
  ch = chan{};
  ch.t = &t;
  t.untouched = true; // until program() gives it to the core
  const usb::pipe& p = *t.p;
  if (!port().enabled) {
    finish(c, std::unexpected(io::error::not_connected));
    return;
  }
  if (p.max_packet == 0 || p.max_packet > 1024 || p.endpoint > 15 || p.address > 127 ||
      p.type == usb::transfer_type::isochronous) {
    finish(c, std::unexpected(io::error::invalid_argument));
    return;
  }
  if constexpr (translates_transactions)
    if (!split_admit(c)) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
  if (p.type == usb::transfer_type::control) {
    const std::uint32_t room =
        t.setup.in() ? usb::control_in_room(p, t.setup.length) : t.setup.length;
    if (t.setup.in() ? t.buffer.tailroom() < room : t.buffer.size() != t.setup.length) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
    begin_setup(c);
    return;
  }
  if (p.dir == usb::direction::in) {
    // Up to the lease's room in whole packets, as far as HCTSIZ can count (XFERSIZE
    // bytes, PKTCNT packets).
    t.requested = usb::in_request_size(p, t.buffer.empty() ? 0 : t.buffer.tailroom());
    std::uint32_t cap =
        std::min(max_transfer - max_transfer % p.max_packet, max_packets * p.max_packet);
    if constexpr (translates_transactions)
      if (splitting(c) && p.max_packet % 4 != 0)
        cap = p.max_packet; // the next packet's address would not be aligned
    if (t.requested > cap)
      t.requested = cap;
    if (t.requested == 0) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
  } else {
    t.requested = t.buffer.size();
    if (t.requested > max_transfer) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
  }
  ch.stage = stage_kind::transfer;
  begin_data(c, p.dir == usb::direction::in, t.requested, p.toggle);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::begin_setup(unsigned c) noexcept {
  chan& ch = ch_[c];
  ch.stage = stage_kind::setup;
  ch.t->setup.encode(std::span<std::byte, 8>(bufs_[c].small, 8));
  program_small(c, false, 8, bits::pid_setup);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::begin_status(unsigned c) noexcept {
  chan& ch = ch_[c];
  ch.stage = stage_kind::status;
  const bool in = ch.t->setup.length == 0 || !ch.t->setup.in();
  program_small(c, in, 0, bits::pid_data1);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::program_small(unsigned c, bool in, std::uint32_t bytes,
                                 std::uint32_t pid) noexcept {
  chan& ch = ch_[c];
  ch.buf = lease::borrow(std::span<std::byte>(bufs_[c].small));
  const auto dir = in ? machine::dma_direction::from_device : machine::dma_direction::to_device;
  const auto a = dma_->map(ch.buf, dir);
  if (!a) {
    ++stats_.dma_map_failures;
    ch.buf.reset();
    finish(c, std::unexpected(io::error::no_buffer_space));
    return;
  }
  ch.mapped_small = true;
  ch.in = in;
  ch.bounced = false;
  program(c, in, bytes, 1, pid, *a);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::begin_data(unsigned c, bool in, std::uint32_t bytes, bool toggle) noexcept {
  chan& ch = ch_[c];
  usb::transfer& t = *ch.t;
  ch.in = in;
  const std::uint16_t mps = t.p->max_packet;
  std::uint32_t packets = bytes == 0 ? 1 : (bytes + mps - 1) / mps;
  if (in)
    bytes = packets * mps; // whole packets: the room checked in start()
  if (packets > max_packets) {
    finish(c, std::unexpected(io::error::invalid_argument));
    return;
  }
  const std::byte* at = in ? t.buffer.bytes().data() + t.buffer.size() : t.buffer.bytes().data();
  const bool direct = !t.buffer.empty() && reinterpret_cast<std::uintptr_t>(at) % 4 == 0 &&
                      (!in || machine::owns_dma_lines<Dma>(t.buffer, t.buffer.size(), bytes));
  if (!direct && in && ch.stage == stage_kind::transfer && bytes > bounce_bytes) {
    packets = bounce_bytes / mps; // as if the lease had that much room
    t.requested = bytes = packets * mps;
  }
  const auto dir = in ? machine::dma_direction::from_device : machine::dma_direction::to_device;
  std::expected<dma_addr, machine::dma_error> a;
  if (direct) {
    a = dma_->map(t.buffer, in ? machine::dma_read_direction(t.buffer) : dir);
    if (a) {
      ch.mapped_lease = true;
      a = dma_addr{a->value + static_cast<std::uint64_t>(at - t.buffer.bytes().data())};
    }
  } else {
    if (bytes > bounce_bytes) {
      finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
    ++stats_.bounced;
    if (!in && bytes > 0)
      std::memcpy(bufs_[c].bounce, at, bytes);
    ch.buf = lease::borrow(std::span<std::byte>(bufs_[c].bounce));
    a = dma_->map(ch.buf, dir);
    if (a)
      ch.mapped_small = true;
    ch.bounced = true;
  }
  if (!a) {
    ++stats_.dma_map_failures;
    ch.buf.reset();
    ch.mapped_lease = false;
    finish(c, std::unexpected(io::error::no_buffer_space));
    return;
  }
  if (a->value > 0xffffffffull - bytes) {
    end_stage(c);
    finish(c, std::unexpected(io::error::invalid_argument));
    return;
  }
  ch.in = in;
  program(c, in, bytes, packets, toggle ? bits::pid_data1 : bits::pid_data0, *a);
}

template <regs::bus B, machine::dma_domain Dma>
std::uint32_t host<B, Dma>::characteristics(unsigned c) noexcept {
  const usb::pipe& p = *ch_[c].t->p;
  return p.max_packet | (std::uint32_t{p.endpoint} << bits::hcchar_epnum_shift) |
         (ch_[c].in ? bits::hcchar_epdir_in : 0) |
         (std::uint32_t(p.type) << bits::hcchar_eptype_shift) | bits::hcchar_mc_one |
         (std::uint32_t{p.address} << bits::hcchar_devaddr_shift) |
         (p.speed == usb::speed::low ? bits::hcchar_lspddev : 0);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::program(unsigned c, bool in, std::uint32_t bytes, std::uint32_t packets,
                           std::uint32_t pid, dma_addr a) noexcept {
  chan& ch = ch_[c];
  const usb::pipe& p = *ch.t->p;
  ch.in = in;
  ch.bytes = bytes;
  ch.packets = packets;
  ch.t->untouched = false;
  ++stats_.stages;
  if constexpr (translates_transactions)
    if (splitting(c)) {
      split_begin(c, pid, static_cast<std::uint32_t>(a.value));
      return;
    }
  std::uint32_t hcchar = characteristics(c);
  if (p.type == usb::transfer_type::interrupt && (r_.template read<reg::hfnum>().raw() & 1) == 0)
    hcchar |= bits::hcchar_oddfrm; // the next frame is odd
  write_ch(c, reg::hcint, bits::hcint_all);
  write_ch(c, reg::hcintmsk, bits::hcint_chhltd);
  write_ch(c, reg::hcsplt, 0);
  write_ch(c, reg::hctsiz,
           (bytes & bits::hctsiz_xfersize_mask) | (packets << bits::hctsiz_pktcnt_shift) |
               (pid << bits::hctsiz_pid_shift));
  write_ch(c, reg::hcdma, static_cast<std::uint32_t>(a.value));
  r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() | (1u << c));
  barrier::dma_rmb(); // what was read of the buffer before, before it goes back
  barrier::dma_wmb(); // the stage's buffer before the channel starts reading it
  write_ch(c, reg::hcchar, hcchar | bits::hcchar_chena);
}

template <regs::bus B, machine::dma_domain Dma>
std::uint32_t host<B, Dma>::end_stage(unsigned c) noexcept {
  chan& ch = ch_[c];
  const std::uint32_t tsiz = read_ch(c, reg::hctsiz);
  barrier::dma_rmb(); // the halt and the count before the buffer the device wrote
  std::uint32_t left = tsiz & bits::hctsiz_xfersize_mask;
  if constexpr (translates_transactions)
    if (splitting(c))
      left = ch.bytes - split_.channels[c].done; // HCTSIZ is the last packet's
  std::uint32_t moved = ch.in ? (left <= ch.bytes ? ch.bytes - left : 0) : ch.bytes;
  const auto dir = ch.in ? machine::dma_direction::from_device : machine::dma_direction::to_device;
  if (ch.mapped_lease)
    dma_->unmap(ch.t->buffer, ch.in ? machine::dma_read_direction(ch.t->buffer) : dir);
  if (ch.mapped_small)
    dma_->unmap(ch.buf, dir);
  if (ch.bounced && ch.in && ch.stage != stage_kind::status) {
    usb::transfer& t = *ch.t;
    moved = std::min(moved, t.buffer.tailroom());
    std::memcpy(t.buffer.bytes().data() + t.buffer.size(), bufs_[c].bounce, moved);
  }
  ch.mapped_lease = ch.mapped_small = ch.bounced = false;
  ch.buf.reset();
  return moved;
}

template <regs::bus B, machine::dma_domain Dma>
std::uint32_t host<B, Dma>::packets_moved(unsigned c) noexcept {
  if constexpr (translates_transactions)
    if (splitting(c))
      return split_.channels[c].packets;
  const std::uint32_t left =
      (read_ch(c, reg::hctsiz) >> bits::hctsiz_pktcnt_shift) & bits::hctsiz_pktcnt_mask;
  return left <= ch_[c].packets ? ch_[c].packets - left : 0;
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::service_channel(unsigned c) noexcept {
  std::uint32_t hcint = read_ch(c, reg::hcint);
  write_ch(c, reg::hcint, hcint); // acknowledged
  if (!(hcint & bits::hcint_chhltd))
    return false;
  chan& ch = ch_[c];
  if (ch.t == nullptr) {
    ++stats_.stray_halts;
    r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() & ~(1u << c));
    return true;
  }
  if constexpr (translates_transactions)
    if (splitting(c) && !ch.lost) {
      const auto how = split_ended(c, hcint);
      if (!how)
        return true;
      hcint = *how;
    }
  usb::transfer& t = *ch.t;
  usb::pipe& p = *t.p;
  const std::uint32_t pkts = packets_moved(c);
  const std::uint32_t moved = end_stage(c);
  // An OUT packet the count leaves out may still have arrived when its acknowledgement was
  // lost (an error bit), or be in a hub's transaction translator (a split): not known then.
  constexpr std::uint32_t errors =
      bits::hcint_xacterr | bits::hcint_bblerr | bits::hcint_datatglerr | bits::hcint_ahberr;
  t.untouched = pkts == 0 && (hcint & errors) == 0;
  if constexpr (translates_transactions)
    t.untouched = t.untouched && !splitting(c);
  // A halt this driver asked for ends the transfer (the core let go of the buffer),
  // unless the transfer had completed first (a bulk or interrupt transfer: its data is
  // delivered; a control stage that completed is still cut short).
  // For an interrupt IN pipe (usb::pipe::in_doubt): a packet with the other data PID is one that
  // was taken already, or the one after a packet that was lost.
  const bool polled =
      ch.stage == stage_kind::transfer && ch.in && p.type == usb::transfer_type::interrupt;
  if (polled && pkts != 0)
    p.in_doubt = false;
  const bool other_pid =
      polled && (hcint & bits::hcint_datatglerr) && !(hcint & bits::hcint_xacterr);
  const bool packet_lost = other_pid && p.in_doubt;
  if (ch.halting && !packet_lost &&
      (ch.lost || ch.stage != stage_kind::transfer || !(hcint & bits::hcint_xfercompl))) {
    if constexpr (translates_transactions) // the hub may have taken one from the device
      if (polled && splitting(c) && !(hcint & bits::hcint_nak))
        p.in_doubt = true;
    if (ch.stage == stage_kind::transfer && ch.in)
      t.buffer.commit(std::min(moved, t.buffer.tailroom()));
    if (ch.stage == stage_kind::transfer && (pkts & 1))
      p.toggle = !p.toggle;
    ++(ch.lost ? stats_.port_losses : stats_.cancels);
    park(c);
    finish(c, std::unexpected(ch.lost ? io::error::not_connected : io::error::canceled));
    return true;
  }
  if (hcint & bits::hcint_xfercompl) {
    switch (ch.stage) {
    case stage_kind::setup:
      if (t.setup.length > 0)
        begin_data_stage(c);
      else
        begin_status(c);
      return true;
    case stage_kind::data:
      if (ch.in) {
        // The stage asked for whole packets; what came past wLength is not the answer.
        std::uint32_t n = moved;
        if (n > t.setup.length) {
          ++stats_.control_overruns;
          n = t.setup.length;
        }
        n = std::min(n, t.buffer.tailroom());
        t.buffer.commit(n);
        ch.moved = n;
      } else {
        ch.moved = ch.bytes;
      }
      begin_status(c);
      return true;
    case stage_kind::status:
      if constexpr (translates_transactions)
        split_learn(t);
      finish(c, std::size_t{ch.moved});
      return true;
    case stage_kind::transfer:
      if (pkts & 1)
        p.toggle = !p.toggle;
      if (ch.in) {
        t.buffer.commit(std::min(moved, t.buffer.tailroom()));
        finish(c, std::size_t{moved});
      } else {
        finish(c, std::size_t{ch.bytes});
      }
      return true;
    }
  }
  if (ch.stage == stage_kind::transfer && (pkts & 1))
    p.toggle = !p.toggle;
  if (ch.stage == stage_kind::transfer && ch.in)
    t.buffer.commit(std::min(moved, t.buffer.tailroom()));
  io::error e = io::error::io_failure;
  if (hcint & bits::hcint_stall) {
    ++stats_.stalls;
    // The endpoint is halted; CLEAR_FEATURE(ENDPOINT_HALT) restarts it at DATA0 (9.4.5),
    // and the class driver that sends it resets the pipe's toggle (cdc_ecm.hpp does).
    e = io::error::unsupported;
  } else if (hcint & bits::hcint_bblerr) {
    ++stats_.babble;
    e = io::error::message_too_long;
  } else if (hcint & bits::hcint_nak) {
    ++stats_.naks;
    e = p.type == usb::transfer_type::interrupt ? io::error::timed_out : io::error::io_failure;
  } else if (hcint & bits::hcint_ahberr) {
    ++stats_.ahb_errors;
  } else if (hcint & bits::hcint_datatglerr) {
    ++stats_.toggle_errors;
    if (other_pid && !packet_lost)
      e = io::error::timed_out;
  } else if (hcint & bits::hcint_frmovrun) {
    ++stats_.frame_overruns;
    e = io::error::timed_out;
  } else {
    ++stats_.transaction_errors;
  }
  // A packet that was sent again leaves a doubt too: a device that never changes its PID would send
  // all others so.
  if (polled && (other_pid || (e != io::error::timed_out && e != io::error::unsupported)))
    p.in_doubt = !packet_lost;
  finish(c, std::unexpected(e));
  return true;
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::begin_data_stage(unsigned c) noexcept {
  chan& ch = ch_[c];
  ch.stage = stage_kind::data;
  const bool in = ch.t->setup.in();
  begin_data(c, in, ch.t->setup.length, true);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::finish(unsigned c, io::result<std::size_t> r) noexcept {
  chan& ch = ch_[c];
  usb::transfer* t = ch.t;
  r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() & ~(1u << c));
  write_ch(c, reg::hcintmsk, 0);
  ch = chan{};
  if constexpr (translates_transactions) {
    split_.channels[c] = {};
    if (t == &split_.clear_request) {
      split_cleared(r.has_value());
      return;
    }
  }
  if (t != nullptr)
    q_.finish(*t, std::move(r));
}

} // namespace vtr::dwc2
