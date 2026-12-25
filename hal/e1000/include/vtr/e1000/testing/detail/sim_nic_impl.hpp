// The bodies of sim_nic.hpp's functions. Their declarations and contracts are in
// `../sim_nic.hpp`, which includes this file at its end; included first, it includes
// sim_nic.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/e1000/testing/sim_nic.hpp> // IWYU pragma: keep

namespace vtr::e1000::testing {

inline dma_addr host_dma::address_of(const void* memory) noexcept {
  return dma_addr{reinterpret_cast<std::uintptr_t>(memory)};
}

inline std::expected<dma_addr, machine::dma_error> host_dma::map(const lease& buffer,
                                                                 direction dir) noexcept {
  if (capacity >= 0 && live >= capacity) {
    ++refused;
    return std::unexpected(machine::dma_error::exhausted);
  }
  const auto r = machine::dma_range(buffer);
  if (!held.emplace(r.data(), entry{r.size(), dir}).second)
    ++mismatched;
  ++live;
  return address_of(r.data());
}

inline void host_dma::unmap(const lease& buffer, direction dir) noexcept {
  const auto it = held.find(machine::dma_range(buffer).data());
  if (it == held.end() || it->second.dir != dir)
    ++mismatched;
  if (it != held.end())
    held.erase(it);
  --live;
}

inline std::expected<dma_addr, machine::dma_error>
host_dma::map_static(std::span<const std::byte> memory) noexcept {
  if (refuse_static)
    return std::unexpected(machine::dma_error::unaddressable);
  held_static[memory.data()] = memory.size();
  ++live_static;
  return dma_addr{address_of(memory.data()).value + static_bias};
}

inline void host_dma::unmap_static(std::span<const std::byte> memory) noexcept {
  const auto it = held_static.find(memory.data());
  if (it == held_static.end() || it->second != memory.size())
    ++mismatched;
  if (it != held_static.end())
    held_static.erase(it);
  --live_static;
}

inline bool host_dma::covers(const std::byte* at, std::size_t size, direction dir) const noexcept {
  auto it = held.upper_bound(at);
  if (it != held.begin()) {
    --it;
    if (at >= it->first && at + size <= it->first + it->second.size &&
        (it->second.dir == dir || it->second.dir == direction::both))
      return true;
  }
  auto st = held_static.upper_bound(at);
  if (st != held_static.begin()) {
    --st;
    if (at >= st->first && at + size <= st->first + st->second)
      return true;
  }
  return false;
}

template <class Chip>
sim_nic<Chip>::sim_nic(host_dma& dma, options chosen) : dma_(&dma), o_(chosen) {
  declare();
  reset();
}

template <class Chip>
bool sim_nic<Chip>::deliver(std::span<const std::byte> frame) {
  if (o_.removed || !(rctl() & bits::rctl_en) || !link_up() || !rx_queue_enabled() ||
      frame.size() < 14) {
    ++rx_dropped;
    return false;
  }
  if (!accepts(frame)) {
    ++rx_dropped;
    return false;
  }
  const std::uint32_t n = rdlen() / desc_bytes, bsize = rx_bufsize();
  if (n == 0 || bsize == 0) {
    ++rx_dropped;
    return false;
  }
  const std::size_t need = (frame.size() + bsize - 1) / bsize;
  if (free_rx() < need) {
    ++rx_dropped;
    return false;
  }
  std::size_t off = 0;
  while (off < frame.size()) {
    std::byte* d = ring(rdba(), rdh_);
    if (d == nullptr)
      return false;
    auto* buf = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(load64(d)));
    const std::size_t len = std::min<std::size_t>(bsize, frame.size() - off);
    if (!dma_->covers(buf, bsize, machine::dma_direction::from_device)) {
      violations.push_back("receive descriptor names memory not mapped for the device");
      return false;
    }
    std::memcpy(buf, frame.data() + off, len);
    off += len;
    write_rx_back(d, static_cast<std::uint16_t>(len), off == frame.size(), 0);
    rdh_ = (rdh_ + 1) % n;
  }
  rx_written();
  return true;
}

template <class Chip>
bool sim_nic<Chip>::forge_rx(std::uint16_t length, bool eop, std::uint32_t errors) {
  const std::uint32_t n = rdlen() / desc_bytes;
  if (n == 0 || free_rx() == 0)
    return false;
  write_rx_back(ring(rdba(), rdh_), length, eop, errors);
  rdh_ = (rdh_ + 1) % n;
  rx_written();
  return true;
}

template <class Chip>
void sim_nic<Chip>::forge_done(bool rx, std::uint32_t index) {
  std::byte* d = ring(rx ? rdba() : tdba(), index);
  if (d == nullptr)
    return;
  if (rx) {
    // Status and length only: the buffer address the driver wrote stays.
    if constexpr (igb) {
      put32(d + 8, 3u);
      put16(d + 12, 60);
    } else {
      put16(d + 8, 60);
      d[12] = std::byte{3};
    }
  } else
    d[12] |= std::byte{1};
}

template <class Chip>
void sim_nic<Chip>::set_link(bool up) {
  o_.cable = up;
  update_link();
}

template <class Chip>
std::uint32_t sim_nic<Chip>::free_rx() const noexcept {
  const std::uint32_t n = rdlen() / desc_bytes, t = rx_tail();
  return n == 0 ? 0 : (t + n - rdh_) % n;
}

template <class Chip>
std::uint32_t sim_nic<Chip>::reg32(std::uint32_t off) const noexcept {
  return static_cast<std::uint32_t>(s.peek(off));
}

template <class Chip>
unsigned sim_nic<Chip>::total_interrupts() const noexcept {
  unsigned t = 0;
  for (unsigned v : interrupts)
    t += v;
  return t;
}

template <class Chip>
std::uint64_t sim_nic<Chip>::load64(const std::byte* p) {
  std::uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}

template <class Chip>
std::uint32_t sim_nic<Chip>::load32(const std::byte* p) {
  std::uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

template <class Chip>
std::uint64_t sim_nic<Chip>::rdba() const noexcept {
  return reg32(Chip::rdbal::offset) | (std::uint64_t{reg32(Chip::rdbah::offset)} << 32);
}

template <class Chip>
std::uint64_t sim_nic<Chip>::tdba() const noexcept {
  return reg32(Chip::tdbal::offset) | (std::uint64_t{reg32(Chip::tdbah::offset)} << 32);
}

template <class Chip>
bool sim_nic<Chip>::rx_queue_enabled() const noexcept {
  if constexpr (igb)
    return reg32(Chip::rxdctl::offset) & igb_chip::queue_enable;
  else
    return true;
}

template <class Chip>
bool sim_nic<Chip>::tx_queue_enabled() const noexcept {
  if constexpr (igb)
    return reg32(Chip::txdctl::offset) & igb_chip::queue_enable;
  else
    return true;
}

template <class Chip>
std::uint32_t sim_nic<Chip>::rx_bufsize() const noexcept {
  if constexpr (igb) {
    const std::uint32_t srr = reg32(Chip::srrctl::offset);
    if ((srr >> 25 & 7) != 1)
      return 0; // only one-buffer advanced descriptors are modelled
    return (srr & 0x7f) * 1024;
  } else {
    return (rctl() >> 16 & 3) == 0 && !(rctl() & (1u << 25)) ? 2048 : 0;
  }
}

template <class Chip>
std::byte* sim_nic<Chip>::ring(std::uint64_t base, std::uint32_t i) {
  auto* p = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(base)) + std::size_t{i} * 16;
  if (!dma_->covers(p, 16, machine::dma_direction::both)) {
    violations.push_back("descriptor ring outside the driver's mapped memory");
    return nullptr;
  }
  return p;
}

template <class Chip>
bool sim_nic<Chip>::accepts(std::span<const std::byte> f) const noexcept {
  const auto dst0 = std::to_integer<std::uint8_t>(f[0]);
  bool bcast = true;
  for (int i = 0; i < 6; ++i)
    bcast = bcast && f[i] == std::byte{0xff};
  if (bcast)
    return rctl() & bits::rctl_bam;
  if (dst0 & 1)
    return rctl() & bits::rctl_mpe;
  const std::uint32_t ral = reg32(reg::ral0::offset), rah = reg32(reg::rah0::offset);
  if (!(rah & bits::rah_av))
    return false;
  for (int i = 0; i < 6; ++i) {
    const auto b = static_cast<std::uint8_t>(i < 4 ? ral >> (8 * i) : rah >> (8 * (i - 4)));
    if (std::to_integer<std::uint8_t>(f[i]) != b)
      return false;
  }
  return true;
}

template <class Chip>
void sim_nic<Chip>::write_rx_back(std::byte* d, std::uint16_t len, bool eop, std::uint32_t errors) {
  if constexpr (igb) {
    std::memset(d, 0, 16);
    put32(d + 8, 1u | (eop ? 2u : 0u) | errors);
    put16(d + 12, len);
  } else {
    put16(d + 8, len);
    put16(d + 10, 0);
    d[12] = std::byte{static_cast<std::uint8_t>(1u | (eop ? 2u : 0u))};
    d[13] = std::byte{static_cast<std::uint8_t>(errors)};
  }
}

template <class Chip>
void sim_nic<Chip>::rx_written() {
  if constexpr (igb) {
    const std::uint32_t e = reg32(Chip::ivar0::offset) & 0xff;
    if (e & igb_chip::ivar_valid)
      raise_eicr(1u << (e & 0x1f));
    raise_icr(igb_icr_rxdw);
  } else {
    raise_icr(e_rxq0);
  }
}

template <class Chip>
void sim_nic<Chip>::process_tx() {
  if (o_.removed || !lu_ || !(reg32(reg::tctl::offset) & bits::tctl_en) || !tx_queue_enabled())
    return;
  const std::uint32_t n = tdlen() / desc_bytes;
  const std::uint32_t tail = reg32(Chip::tdt::offset);
  if (n == 0)
    return;
  bool any = false;
  while (tdh_ != tail) {
    std::byte* d = ring(tdba(), tdh_);
    if (d == nullptr)
      return;
    auto* buf = reinterpret_cast<const std::byte*>(static_cast<std::uintptr_t>(load64(d)));
    const std::uint32_t w2 = load32(d + 8), w3 = load32(d + 12);
    std::uint16_t len;
    bool eop, rs;
    if constexpr (igb) {
      if (!(w2 & igb_chip::tx_dext) || (w2 >> 20 & 0xf) != 3)
        violations.push_back("transmit descriptor is not an advanced data descriptor");
      len = static_cast<std::uint16_t>(w2);
      eop = w2 & igb_chip::tx_eop;
      rs = w2 & igb_chip::tx_rs;
      if (!(w2 & igb_chip::tx_ifcs))
        violations.push_back("transmit descriptor without IFCS");
      if (eop && frame_.empty() && (w3 >> 14) != len)
        violations.push_back("transmit PAYLEN is not the frame's length");
    } else {
      const auto cmd = static_cast<std::uint8_t>(w2 >> 24);
      if (cmd & (1u << 5))
        violations.push_back("legacy transmit descriptor with DEXT");
      if (!(cmd & 2))
        violations.push_back("transmit descriptor without IFCS");
      len = static_cast<std::uint16_t>(w2);
      eop = cmd & 1;
      rs = cmd & 8;
    }
    if (len == 0)
      violations.push_back("transmit descriptor of length 0");
    else if (!dma_->covers(buf, len, machine::dma_direction::to_device))
      violations.push_back("transmit descriptor names memory not mapped for the device");
    else if (o_.record_tx)
      frame_.insert(frame_.end(), buf, buf + len);
    if (eop && o_.record_tx) {
      sent.push_back(std::move(frame_));
      frame_.clear();
    }
    if (rs)
      d[12] |= std::byte{1}; // DD (legacy status byte; advanced: bit 0 of the last dword)
    tdh_ = (tdh_ + 1) % n;
    any = true;
  }
  if (any) {
    if constexpr (igb)
      raise_icr(igb_icr_txdw);
    else
      raise_icr(e_txq0);
  }
}

template <class Chip>
void sim_nic<Chip>::notify(unsigned vec, unsigned limit) {
  if (vec >= limit) {
    violations.push_back("MSI-X vector past the device's table");
    return;
  }
  ++interrupts[vec];
}

template <class Chip>
void sim_nic<Chip>::e_notify(std::uint32_t raised, std::uint32_t cause, unsigned shift) {
  if (!(raised & cause))
    return;
  const std::uint32_t ent = reg32(e1000e_chip::ivar::offset) >> shift & 0xf;
  if (ent & e1000e_chip::ivar_valid)
    notify(ent & 7, e1000e_chip::msix_vectors);
  const std::uint32_t ac = reg32(e1000e_chip::eiac::offset) & cause;
  icr_ &= ~ac;
  if (!(reg32(reg::ctrl_ext::offset) & ctrl_ext_iame))
    ims_ &= ~ac;
}

template <class Chip>
void sim_nic<Chip>::e_raise(std::uint32_t old) {
  if (icr_ & bits::icr_lsc)
    icr_ |= e_other;
  const std::uint32_t raised = icr_ & ims_ & ~old;
  e_notify(raised, e_rxq0, 0);
  e_notify(raised, e_txq0, 8);
  e_notify(raised, e_other, 16);
}

template <class Chip>
void sim_nic<Chip>::raise_icr(std::uint32_t cause) {
  const std::uint32_t old = icr_ & ims_;
  icr_ |= cause;
  if constexpr (igb) {
    if (!(reg32(Chip::gpie::offset) & igb_chip::gpie_msix_mode))
      return;
    if (icr_ & ims_ & ~old) {
      const std::uint32_t e = reg32(Chip::ivar_misc::offset) >> 8 & 0xff;
      if (e & igb_chip::ivar_valid)
        raise_eicr(1u << (e & 0x1f));
    }
  } else {
    e_raise(old);
  }
}

template <class Chip>
void sim_nic<Chip>::raise_eicr(std::uint32_t b) {
  const std::uint32_t old = eicr_ & eims_;
  eicr_ |= b;
  const std::uint32_t raised = eicr_ & eims_ & ~old;
  for (unsigned v = 0; v < 32; ++v)
    if (raised & (1u << v)) {
      notify(v, igb_chip::msix_vectors);
      eicr_ &= ~(reg32(igb_chip::eiac::offset) & (1u << v));
    }
}

template <class Chip>
void sim_nic<Chip>::set_ims(std::uint32_t v) {
  const std::uint32_t old = icr_ & ims_;
  ims_ |= v;
  if constexpr (igb) {
    if ((icr_ & ims_ & ~old) && (reg32(Chip::gpie::offset) & igb_chip::gpie_msix_mode)) {
      const std::uint32_t e = reg32(Chip::ivar_misc::offset) >> 8 & 0xff;
      if (e & igb_chip::ivar_valid)
        raise_eicr(1u << (e & 0x1f));
    }
  } else {
    e_raise(old);
  }
}

template <class Chip>
void sim_nic<Chip>::set_eims(std::uint32_t v) {
  const std::uint32_t old = eicr_ & eims_;
  eims_ |= v;
  const std::uint32_t raised = eicr_ & eims_ & ~old;
  for (unsigned b = 0; b < 32; ++b)
    if (raised & (1u << b)) {
      notify(b, igb_chip::msix_vectors);
      eicr_ &= ~(reg32(igb_chip::eiac::offset) & (1u << b));
    }
}

template <class Chip>
void sim_nic<Chip>::update_link() {
  const bool up = o_.cable && (!igb || autoneg_done_);
  if (up == lu_)
    return;
  lu_ = up;
  raise_icr(bits::icr_lsc);
  process_tx(); // what waited for the link
}

template <class Chip>
void sim_nic<Chip>::mdic_write(std::uint32_t v) {
  const std::uint32_t phy = v >> bits::mdic_phy_shift & 0x1f, r = v >> bits::mdic_reg_shift & 0x1f;
  const std::uint32_t op = v & (3u << 26);
  if (o_.mdic_never_ready) {
    s.poke(reg::mdic::offset, v & ~bits::mdic_ready);
    return;
  }
  if (phy != bits::phy_address || o_.phy_error ||
      (op != bits::mdic_op_read && op != bits::mdic_op_write)) {
    s.poke(reg::mdic::offset, v | bits::mdic_ready | bits::mdic_error);
    return;
  }
  if (op == bits::mdic_op_read) {
    s.poke(reg::mdic::offset, (v & ~0xffffu) | phy_[r] | bits::mdic_ready);
    return;
  }
  const auto data = static_cast<std::uint16_t>(v);
  phy_[r] = static_cast<std::uint16_t>(data & ~bits::bmcr_anrestart);
  s.poke(reg::mdic::offset, v | bits::mdic_ready);
  if (r == bits::phy_bmcr && (data & bits::bmcr_anrestart) && (data & bits::bmcr_autoen)) {
    ++autoneg_restarts;
    autoneg_done_ = true;
    update_link();
  }
}

template <class Chip>
void sim_nic<Chip>::reset() {
  ++resets;
  icr_ = ims_ = eicr_ = eims_ = 0;
  rdh_ = tdh_ = 0;
  last_rdt_ = last_tdt_ = 0;
  frame_.clear();
  std::memset(phy_, 0, sizeof phy_);
  phy_[bits::phy_bmcr] = bits::bmcr_autoen | (1u << 6) | (1u << 8); // 1000 Mb/s, full duplex
  s.poke(reg::ctrl::offset,
         igb ? (bits::ctrl_fd | bits::ctrl_lrst) : (bits::ctrl_fd | bits::ctrl_slu));
  for (std::uint32_t off : {reg::ctrl_ext::offset, reg::mdic::offset, reg::rctl::offset,
                            reg::tctl::offset, reg::tipg::offset})
    s.poke(off, 0);
  for (std::uint32_t off :
       {Chip::rdbal::offset, Chip::rdbah::offset, Chip::rdlen::offset, Chip::rdt::offset,
        Chip::tdbal::offset, Chip::tdbah::offset, Chip::tdlen::offset, Chip::tdt::offset})
    s.poke(off, 0);
  if constexpr (igb) {
    for (std::uint32_t off : {Chip::srrctl::offset, Chip::gpie::offset, Chip::eiac::offset,
                              Chip::ivar0::offset, Chip::ivar_misc::offset})
      s.poke(off, 0);
    s.poke(Chip::rxdctl::offset, igb_chip::queue_enable | (1u << 16)); // queue 0 enabled
    s.poke(Chip::txdctl::offset, igb_chip::queue_enable);
    autoneg_done_ = false;
  } else {
    s.poke(Chip::eiac::offset, 0);
    s.poke(Chip::ivar::offset, 0);
  }
  std::uint32_t ral = 0, rah = o_.mac_valid ? bits::rah_av : 0;
  for (int i = 0; i < 4; ++i)
    ral |= std::uint32_t{o_.mac.bytes[i]} << (8 * i);
  rah |= o_.mac.bytes[4] | (std::uint32_t{o_.mac.bytes[5]} << 8);
  s.poke(reg::ral0::offset, ral);
  s.poke(reg::rah0::offset, rah);
  lu_ = o_.cable && !igb;
}

template <class Chip>
template <class R>
void sim_nic<Chip>::add(typename space::read_hook r, typename space::write_hook w) {
  s.template add<R>(0, r, w, this);
}

template <class Chip>
void sim_nic<Chip>::tail_moved(std::uint64_t& last, std::uint64_t v, const char* what) noexcept {
#if defined(VTR_BARRIER_TRACE)
  if (v != last && !ordering_.ordered())
    violations.push_back(what);
#else
  (void)what;
#endif
  last = v;
}

template <class Chip>
void sim_nic<Chip>::declare() {
  add<reg::ctrl>(
      [](void* c, slot& sl) noexcept -> std::uint64_t {
        return self(c).o_.removed ? 0xffffffffu : sl.value;
      },
      [](void* c, slot& sl, std::uint64_t v) noexcept {
        auto& m = self(c);
        if (m.o_.removed || !(v & bits::ctrl_rst))
          return;
        m.reset();
        if (m.o_.reset_sticks)
          sl.value |= bits::ctrl_rst;
        m.o_.removed = m.o_.removed_by_reset;
      });
  add<reg::status>([](void* c, slot&) noexcept -> std::uint64_t {
    auto& m = self(c);
    if (m.o_.removed)
      return 0xffffffffu;
    std::uint32_t v = bits::status_lu * m.lu_;
    if (m.o_.master_never_stops || !(m.reg32(reg::ctrl::offset) & bits::ctrl_gio_master_disable))
      v |= bits::status_gio_master_enable;
    return v;
  });
  add<reg::ctrl_ext>();
  add<reg::mdic>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    self(c).mdic_write(static_cast<std::uint32_t>(v));
  });
  add<reg::icr>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).icr_; },
                [](void* c, slot&, std::uint64_t v) noexcept {
                  self(c).icr_ &= ~static_cast<std::uint32_t>(v);
                });
  add<reg::ims>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).ims_; },
                [](void* c, slot&, std::uint64_t v) noexcept {
                  self(c).set_ims(static_cast<std::uint32_t>(v));
                });
  add<reg::imc>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    self(c).ims_ &= ~static_cast<std::uint32_t>(v);
  });
  add<reg::rctl>();
  add<reg::tctl>(nullptr, [](void* c, slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    if (!m.tx_paused)
      m.process_tx();
  });
  add<reg::tipg>();
  add<reg::ral0>();
  add<reg::rah0>();
  // Ring registers: base and length may change only while the queue is stopped.
  const auto ring_reg = [](void* c, slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    if ((m.rctl() & bits::rctl_en) && m.rx_queue_enabled())
      m.violations.push_back("receive ring changed while enabled");
  };
  const auto tx_ring_reg = [](void* c, slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    if ((m.reg32(reg::tctl::offset) & bits::tctl_en) && m.tx_queue_enabled())
      m.violations.push_back("transmit ring changed while enabled");
  };
  add<typename Chip::rdbal>(nullptr, ring_reg);
  add<typename Chip::rdbah>(nullptr, ring_reg);
  add<typename Chip::rdlen>(nullptr, [](void* c, slot& sl, std::uint64_t v) noexcept {
    auto& m = self(c);
    if ((m.rctl() & bits::rctl_en) && m.rx_queue_enabled())
      m.violations.push_back("receive ring changed while enabled");
    if (v % 128 != 0 || v == 0)
      m.violations.push_back("RDLEN is not a non-zero multiple of 128");
    (void)sl;
  });
  add<typename Chip::rdh>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).rdh_; },
                          [](void* c, slot&, std::uint64_t v) noexcept {
                            auto& m = self(c);
                            if ((m.rctl() & bits::rctl_en) && m.rx_queue_enabled())
                              m.violations.push_back("RDH written while receive is enabled");
                            m.rdh_ = static_cast<std::uint32_t>(v);
                          });
  add<typename Chip::rdt>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    const std::uint32_t n = m.rdlen() / desc_bytes;
    if (n != 0 && v >= n)
      m.violations.push_back("RDT past the ring");
    m.tail_moved(m.last_rdt_, v, "RDT moved with no dma_wmb since the last doorbell");
  });
  add<typename Chip::tdbal>(nullptr, tx_ring_reg);
  add<typename Chip::tdbah>(nullptr, tx_ring_reg);
  add<typename Chip::tdlen>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    if ((m.reg32(reg::tctl::offset) & bits::tctl_en) && m.tx_queue_enabled())
      m.violations.push_back("transmit ring changed while enabled");
    if (v % 128 != 0 || v == 0)
      m.violations.push_back("TDLEN is not a non-zero multiple of 128");
  });
  add<typename Chip::tdh>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).tdh_; },
                          [](void* c, slot&, std::uint64_t v) noexcept {
                            auto& m = self(c);
                            if ((m.reg32(reg::tctl::offset) & bits::tctl_en) &&
                                m.tx_queue_enabled())
                              m.violations.push_back("TDH written while transmit is enabled");
                            m.tdh_ = static_cast<std::uint32_t>(v);
                          });
  add<typename Chip::tdt>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    const std::uint32_t n = m.tdlen() / desc_bytes;
    if (n != 0 && v >= n)
      m.violations.push_back("TDT past the ring");
    m.tail_moved(m.last_tdt_, v, "TDT moved with no dma_wmb since the last doorbell");
    if (!m.tx_paused)
      m.process_tx();
  });
  if constexpr (igb) {
    add<typename Chip::srrctl>();
    const auto qctl = [](void* c, slot& sl, std::uint64_t v) noexcept {
      if (self(c).o_.queue_never_enables)
        sl.value = v & ~std::uint64_t{igb_chip::queue_enable};
    };
    add<typename Chip::rxdctl>(nullptr, qctl);
    add<typename Chip::txdctl>(nullptr, qctl);
    add<typename Chip::gpie>();
    add<typename Chip::eims>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).eims_; },
                             [](void* c, slot&, std::uint64_t v) noexcept {
                               self(c).set_eims(static_cast<std::uint32_t>(v));
                             });
    add<typename Chip::eimc>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
      self(c).eims_ &= ~static_cast<std::uint32_t>(v);
    });
    add<typename Chip::eiac>();
    add<typename Chip::eicr>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).eicr_; },
                             [](void* c, slot&, std::uint64_t v) noexcept {
                               self(c).eicr_ &= ~static_cast<std::uint32_t>(v);
                             });
    add<typename Chip::ivar0>();
    add<typename Chip::ivar_misc>();
  } else {
    add<typename Chip::eiac>();
    add<typename Chip::ivar>();
  }
}

} // namespace vtr::e1000::testing
