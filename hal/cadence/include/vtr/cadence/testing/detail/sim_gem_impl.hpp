// The bodies of sim_gem.hpp's functions. Their declarations and contracts are in
// `../sim_gem.hpp`, which includes this file at its end; included first, it includes
// sim_gem.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/cadence/testing/sim_gem.hpp> // IWYU pragma: keep

namespace vtr::cadence::testing {

inline dma_addr host_dma::address_of(const void* memory) noexcept {
  return dma_addr{reinterpret_cast<std::uintptr_t>(memory)};
}

inline std::expected<dma_addr, machine::dma_error> host_dma::map(const lease& buffer,
                                                                 direction dir) noexcept {
  if (on_map != nullptr)
    on_map(on_map_ctx);
  if (capacity >= 0 && live >= capacity) {
    ++refused;
    return std::unexpected(machine::dma_error::exhausted);
  }
  const auto r = machine::dma_range(buffer);
  if (!held.emplace(r.data(), entry{r.size(), dir}).second)
    ++mismatched;
  ++live;
  return dma_addr{address_of(r.data()).value + lease_bias};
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
  return covers_static(at, size);
}

inline bool host_dma::covers_static(const std::byte* at, std::size_t size) const noexcept {
  auto st = held_static.upper_bound(at);
  if (st != held_static.begin()) {
    --st;
    if (at >= st->first && at + size <= st->first + st->second)
      return true;
  }
  return false;
}

inline sim_gem::sim_gem(host_dma& dma, options chosen) : dma_(&dma), o_(chosen) {
  declare();
  reset();
  mdio_.add_c22(phy_address);
  mdio_.c22p[phy_address].qemu_gem = true;
}

inline bool sim_gem::deliver(std::span<const std::byte> frame) {
  if (!(nwctrl() & gem_bits::nwctrl_re) || !o_.cable || frame.size() < 14 || !accepts(frame)) {
    ++rx_dropped;
    return false;
  }
  if (rx_cached_used_) {
    ++rx_stalled; // QEMU queues it; the tests count it as not taken
    return false;
  }
  const std::uint32_t bsize = std::max<std::uint32_t>(64, (dmacfg() >> 16 & 0xff) * 64);
  const std::size_t length = std::max<std::size_t>(frame.size(), 60);
  std::size_t off = 0;
  bool first = true;
  while (off < frame.size()) {
    if (rx_cached_used_) {
      ++rx_stalled;
      return false; // part of the frame written: the rest lost, as on the device
    }
    std::byte* d = desc_at(rx_ptr_);
    if (d == nullptr)
      return false;
    auto* buf = reinterpret_cast<std::byte*>(
        static_cast<std::uintptr_t>((load32(d) & ~3u) | (std::uint64_t{load32(d + 8)} << 32)));
    const std::size_t len = std::min<std::size_t>(bsize, frame.size() - off);
    if (!dma_->covers(buf, bsize, machine::dma_direction::from_device)) {
      violations.push_back("receive descriptor names memory not mapped for the device");
      return false;
    }
    std::memcpy(buf, frame.data() + off, len);
    off += len;
    std::uint32_t w1 = first ? gem_bits::rx_sof : 0;
    first = false;
    if (off == frame.size())
      w1 |= gem_bits::rx_eof | static_cast<std::uint32_t>(length);
    if (frame[0] == std::byte{0xff})
      w1 |= 1u << 31;
    store32(d + 4, w1);
    store32(d, load32(d) | gem_bits::rx_used);
    advance_rx(d);
  }
  reg_or(gem_reg::rxstatus::offset, 1u << 1);
  raise(gem_bits::isr_rx_complete);
  return true;
}

inline bool sim_gem::forge_rx(std::uint32_t w1) {
  if (rx_cached_used_)
    return false;
  std::byte* d = desc_at(rx_ptr_);
  if (d == nullptr)
    return false;
  store32(d + 4, w1);
  store32(d, load32(d) | gem_bits::rx_used);
  advance_rx(d);
  raise(gem_bits::isr_rx_complete);
  return true;
}

inline void sim_gem::forge_used(bool rx, std::uint32_t index) {
  const std::uint64_t base = rx ? rx_base() : tx_base();
  auto* d = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(base)) + index * 16;
  if (!dma_->covers_static(d, 16))
    return;
  if (rx) {
    store32(d + 4, gem_bits::rx_sof | gem_bits::rx_eof | 60);
    store32(d, load32(d) | gem_bits::rx_used);
  } else {
    store32(d + 4, load32(d + 4) | gem_bits::tx_used);
  }
}

inline void sim_gem::set_cable(bool in) {
  o_.cable = in;
  mdio_.set_cable(phy_address, in);
}

inline void sim_gem::run_tx() {
  tx_started_ = false;
  process_tx();
}

inline std::uint32_t sim_gem::reg32(std::uint32_t off) const noexcept {
  return static_cast<std::uint32_t>(s.peek(off));
}

inline std::uint32_t sim_gem::load32(const std::byte* p) {
  std::uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

inline std::uint64_t sim_gem::hi(std::uint32_t off) const noexcept {
  return addr64() ? std::uint64_t{reg32(off)} << 32 : 0;
}

inline std::byte* sim_gem::desc_at(std::uint64_t a) {
  auto* p = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(a));
  if (!addr64())
    violations.push_back("descriptors used without 64-bit addressing");
  if (!dma_->covers_static(p, 16)) {
    violations.push_back("descriptor outside the driver's mapped memory");
    return nullptr;
  }
  return p;
}

inline void sim_gem::advance_rx(const std::byte* d) {
  if (load32(d) & gem_bits::rx_wrap)
    rx_ptr_ = rx_base();
  else
    rx_ptr_ += 16;
  read_rx_desc();
}

inline void sim_gem::read_rx_desc() {
  std::byte* d = desc_at(rx_ptr_);
  rx_cached_used_ = d == nullptr || (load32(d) & gem_bits::rx_used);
  if (rx_cached_used_) {
    reg_or(gem_reg::rxstatus::offset, gem_bits::rxstatus_bna);
    raise(gem_bits::isr_rx_used);
  }
}

inline void sim_gem::check_parked(bool rx) {
  if (o_.queues < 2)
    return;
  const std::uint64_t a =
      hi(rx ? gem_reg::rbqph::offset : gem_reg::tbqph::offset) | (rx ? q1_rx_ : q1_tx_);
  auto* d = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(a));
  if (!dma_->covers_static(d, 16)) {
    violations.push_back("priority queue 1 points outside the driver's memory");
    return;
  }
  if (rx ? !(load32(d) & gem_bits::rx_used) : !(load32(d + 4) & gem_bits::tx_used))
    violations.push_back("priority queue 1 holds a descriptor the device may use");
}

inline bool sim_gem::accepts(std::span<const std::byte> f) const noexcept {
  bool bcast = true;
  for (int i = 0; i < 6; ++i)
    bcast = bcast && f[i] == std::byte{0xff};
  if (bcast)
    return !(nwcfg() & (1u << 5));
  const bool mc = std::to_integer<std::uint8_t>(f[0]) & 1;
  if ((mc && (nwcfg() & gem_bits::nwcfg_mcast_hash)) || (!mc && (nwcfg() & (1u << 7)))) {
    unsigned h = 0;
    for (unsigned b = 0; b < 6; ++b) {
      unsigned x = 0;
      for (unsigned k = 0; k < 8; ++k) {
        const unsigned bit = b + 6 * k;
        x ^= (std::to_integer<unsigned>(f[bit / 8]) >> (bit % 8)) & 1;
      }
      h |= x << b;
    }
    const std::uint64_t buckets =
        reg32(gem_reg::hashlo::offset) | (std::uint64_t{reg32(gem_reg::hashhi::offset)} << 32);
    if (buckets >> h & 1)
      return true;
  }
  if (!sar_active_)
    return false;
  const std::uint32_t lo = reg32(gem_reg::spaddr1lo::offset),
                      hi16 = reg32(gem_reg::spaddr1hi::offset);
  for (int i = 0; i < 6; ++i) {
    const auto b = static_cast<std::uint8_t>(i < 4 ? lo >> (8 * i) : hi16 >> (8 * (i - 4)));
    if (std::to_integer<std::uint8_t>(f[i]) != b)
      return false;
  }
  return true;
}

inline void sim_gem::raise(std::uint32_t cause) {
  const bool was = isr_ != 0;
  isr_ |= cause & ~imr_;
  if (!was && isr_ != 0)
    ++irq_raises;
}

inline void sim_gem::process_tx() {
  if (!(nwctrl() & gem_bits::nwctrl_te))
    return;
  check_parked(false);
  std::vector<std::byte> frame;
  std::uint64_t first = tx_ptr_;
  std::uint64_t p = tx_ptr_;
  for (unsigned guard = 0; guard < 4096; ++guard) {
    std::byte* d = desc_at(p);
    if (d == nullptr)
      return;
    const std::uint32_t w1 = load32(d + 4);
    if (w1 & gem_bits::tx_used) {
      raise(gem_bits::isr_tx_used); // stopped at a used descriptor (QEMU: queue 0 only)
      break;
    }
    const std::uint32_t len = w1 & gem_bits::tx_len_mask;
    auto* buf = reinterpret_cast<const std::byte*>(
        static_cast<std::uintptr_t>(load32(d) | (std::uint64_t{load32(d + 8)} << 32)));
    if (len == 0) {
      violations.push_back("transmit descriptor of length 0");
      return;
    }
    if (o_.tx_fail_bits != 0) {
      const std::uint32_t why = std::exchange(o_.tx_fail_bits, 0u);
      reg_or(gem_reg::txstatus::offset, why);
      raise((why & gem_bits::txstatus_retry_limit ? gem_bits::isr_tx_retry_limit : 0) |
            (why & gem_bits::txstatus_underrun ? gem_bits::isr_tx_underrun : 0) |
            (why & gem_bits::txstatus_amba_error ? gem_bits::isr_tx_corrupt : 0) |
            (why & gem_bits::txstatus_resp_not_ok ? gem_bits::isr_resp_not_ok : 0));
      if (o_.tx_fail_writes_back)
        store32(d + 4, w1 | gem_bits::tx_used | (1u << 29));
      tx_ptr_ = tx_base();
      return;
    }
    if (frame.size() + len > 1518) {
      violations.push_back("transmit frame longer than 1518 bytes");
      return;
    }
    if (!dma_->covers(buf, len, machine::dma_direction::to_device)) {
      violations.push_back("transmit descriptor names memory not mapped for the device");
      return;
    }
    frame.insert(frame.end(), buf, buf + len);
    const std::uint64_t nextp = (w1 & gem_bits::tx_wrap) ? tx_base() : p + 16;
    if (w1 & gem_bits::tx_last) {
      std::byte* fd = desc_at(first);
      store32(fd + 4, load32(fd + 4) | gem_bits::tx_used);
      tx_ptr_ = nextp;
      first = nextp;
      reg_or(gem_reg::txstatus::offset, 1u << 5);
      raise(gem_bits::isr_tx_complete);
      if (o_.loopback_local || mdio_loop())
        deliver(frame);
      else if (o_.record_tx)
        sent.push_back(frame);
      frame.clear();
    }
    p = nextp;
  }
  reg_or(gem_reg::txstatus::offset, 1u);
}

inline bool sim_gem::mdio_loop() const noexcept {
  return mdio_.c22p[phy_address].regs[phy::c22::bmcr] & phy::c22::bmcr_loopback;
}

inline void sim_gem::write_nwctrl(std::uint32_t v) {
  if (v & gem_bits::nwctrl_clrstat) {
    // Statistics cleared: nothing modelled.
  }
  s.poke(gem_reg::nwctrl::offset, v & ~0x00073e60u); // write-only bits read as 0
  if (v & gem_bits::nwctrl_re) {
    check_parked(true);
    read_rx_desc();
  }
  if (!(v & gem_bits::nwctrl_te)) {
    tx_ptr_ = tx_base();
    tx_started_ = false;
  }
  if (!(v & gem_bits::nwctrl_tstart))
    return;
#if defined(VTR_BARRIER_TRACE)
  if (!ordering_.ordered()) // decision 0095
    violations.push_back("transmit started with no dma_wmb since the last start");
#endif
  if (o_.tx_ignore_starts > 0) {
    --o_.tx_ignore_starts;
    ++tx_starts_lost;
  } else if (o_.tx_paused) {
    tx_started_ = (v & gem_bits::nwctrl_te) != 0;
  } else {
    process_tx();
  }
}

inline void sim_gem::mdio_frame(std::uint32_t v) {
  ++mdio_frames;
  if (!(nwctrl() & gem_bits::nwctrl_mpe))
    violations.push_back("MDIO frame with the management port disabled");
  if ((v >> 16 & 3) != 2)
    violations.push_back("MDIO frame without bits 17:16 set to 10");
  const auto a = static_cast<std::uint8_t>(v >> 23 & 0x1f);
  const auto r = static_cast<std::uint8_t>(v >> 18 & 0x1f);
  const std::uint32_t op = v >> 28 & 3, st = v >> 30;
  const auto data = static_cast<std::uint16_t>(v);
  std::uint16_t out = data;
  if (st == 1) {
    if (op == 2)
      out = mdio_.read(a, r).value_or(0xffff);
    else if (op == 1)
      (void)mdio_.write(a, r, data);
    else
      violations.push_back("clause 22 MDIO frame with a bad operation");
  } else if (st == 0) {
    if (op == 0)
      c45_addr_ = data;
    else if (op == 1)
      (void)mdio_.write45(a, r, c45_addr_, data);
    else if (op == 3)
      out = mdio_.read45(a, r, c45_addr_).value_or(0xffff);
    else
      violations.push_back("clause 45 read-increment frame");
  } else {
    violations.push_back("MDIO frame with a bad start");
  }
  const std::uint32_t done = (v & 0xffff0000u) | out;
  if (o_.mdio_busy_reads > 0) {
    mdio_busy_ = o_.mdio_busy_reads; // the register keeps what was written until the end
    mdio_result_ = done;
    return;
  }
  s.poke(gem_reg::phymntnc::offset, done);
}

inline std::uint64_t sim_gem::read_nwstatus() {
  if (o_.mdio_stuck)
    return 0x2u;
  if (mdio_busy_ > 0) {
    if (--mdio_busy_ == 0)
      s.poke(gem_reg::phymntnc::offset, mdio_result_);
    return 0x2u;
  }
  return 0x6u;
}

inline bool sim_gem::isr_read_clear() const noexcept {
  return o_.dcfg1 & gem_bits::dcfg1_irq_read_clear;
}

inline void sim_gem::reset() {
  isr_ = 0;
  imr_ = 0x07ffffff;
  rx_ptr_ = tx_ptr_ = rxqbase_ = txqbase_ = q1_rx_ = q1_tx_ = 0;
  rx_cached_used_ = true;
  sar_active_ = false;
  s.poke(gem_reg::nwctrl::offset, 0);
  s.poke(gem_reg::nwcfg::offset, 0x00080000);
  s.poke(gem_reg::dmacfg::offset, 0x00020784);
  s.poke(gem_reg::spaddr1lo::offset,
         std::uint32_t{o_.mac.bytes[0]} | (std::uint32_t{o_.mac.bytes[1]} << 8) |
             (std::uint32_t{o_.mac.bytes[2]} << 16) | (std::uint32_t{o_.mac.bytes[3]} << 24));
  s.poke(gem_reg::spaddr1hi::offset,
         std::uint32_t{o_.mac.bytes[4]} | (std::uint32_t{o_.mac.bytes[5]} << 8));
}

template <class R>
void sim_gem::add(space::read_hook r, space::write_hook w) {
  s.add<R>(0, r, w, this);
}

inline void sim_gem::add_at(std::uint32_t off, regs::access a, space::read_hook r,
                            space::write_hook w) {
  s.add(off, 4, a, 0, r, w, this);
}

inline void sim_gem::declare() {
  add<gem_reg::nwctrl>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    self(c).write_nwctrl(static_cast<std::uint32_t>(v));
  });
  const auto ring_reg = [](void* c, slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    if (m.nwctrl() & (gem_bits::nwctrl_re | gem_bits::nwctrl_te))
      m.violations.push_back("queue configuration changed while enabled");
  };
  add<gem_reg::nwcfg>();
  add<gem_reg::nwstatus>(
      [](void* c, slot&) noexcept -> std::uint64_t { return self(c).read_nwstatus(); });
  add<gem_reg::dmacfg>(nullptr, ring_reg);
  // Go: the transmitter busy (stuck, or paused with a start pending and transmit on).
  add<gem_reg::txstatus>([](void* c, slot& sl) noexcept -> std::uint64_t {
    auto& m = self(c);
    const bool go =
        m.o_.tx_go_stuck || (m.o_.tx_paused && m.tx_started_ && (m.nwctrl() & gem_bits::nwctrl_te));
    return sl.value | (go ? gem_bits::txstatus_go : 0);
  });
  add<gem_reg::rxqbase>(
      [](void* c, slot&) noexcept -> std::uint64_t {
        return static_cast<std::uint32_t>(self(c).rx_ptr_);
      },
      [](void* c, slot&, std::uint64_t v) noexcept {
        auto& m = self(c);
        if (m.nwctrl() & gem_bits::nwctrl_re)
          m.violations.push_back("receive queue base written while enabled");
        m.rxqbase_ = static_cast<std::uint32_t>(v) & ~3u;
        m.rx_ptr_ = m.rx_base();
      });
  add<gem_reg::txqbase>(
      [](void* c, slot&) noexcept -> std::uint64_t {
        return static_cast<std::uint32_t>(self(c).tx_ptr_);
      },
      [](void* c, slot&, std::uint64_t v) noexcept {
        auto& m = self(c);
        if (m.nwctrl() & gem_bits::nwctrl_te)
          m.violations.push_back("transmit queue base written while enabled");
        m.txqbase_ = static_cast<std::uint32_t>(v) & ~3u;
        m.tx_ptr_ = m.tx_base();
      });
  add<gem_reg::rxstatus>();
  if (isr_read_clear()) {
    add<gem_reg::isr>([](void* c, slot&) noexcept -> std::uint64_t {
      auto& m = self(c);
      return std::exchange(m.isr_, 0u);
    });
  } else { // clear-on-write: read-write, a read leaves it, the bits written are cleared
    s.add(
        gem_reg::isr::offset, 4, regs::access::rw, 0,
        [](void* c, slot&) noexcept -> std::uint64_t { return self(c).isr_; },
        [](void* c, slot&, std::uint64_t v) noexcept {
          self(c).isr_ &= ~static_cast<std::uint32_t>(v);
        },
        this);
  }
  add<gem_reg::ier>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    self(c).imr_ &= ~static_cast<std::uint32_t>(v);
  });
  add<gem_reg::idr>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    self(c).imr_ |= static_cast<std::uint32_t>(v) & 0x07ffffffu;
  });
  add<gem_reg::imr>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).imr_; });
  add<gem_reg::phymntnc>(nullptr, [](void* c, slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    if (!m.o_.mdio_stuck)
      m.mdio_frame(static_cast<std::uint32_t>(v));
  });
  add<gem_reg::hashlo>();
  add<gem_reg::hashhi>();
  add<gem_reg::spaddr1lo>(
      nullptr, [](void* c, slot&, std::uint64_t) noexcept { self(c).sar_active_ = false; });
  add<gem_reg::spaddr1hi>(
      nullptr, [](void* c, slot&, std::uint64_t) noexcept { self(c).sar_active_ = true; });
  add<gem_reg::modid>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).o_.modid; });
  add<gem_reg::dcfg1>([](void* c, slot&) noexcept -> std::uint64_t { return self(c).o_.dcfg1; });
  add<gem_reg::dcfg6>([](void* c, slot&) noexcept -> std::uint64_t {
    auto& m = self(c);
    std::uint32_t v = m.o_.addr64 ? gem_bits::dcfg6_addr64 : 0;
    for (std::uint32_t q = 1; q < m.o_.queues; ++q)
      v |= 1u << q;
    return v;
  });
  add<gem_reg::tbqph>(nullptr, ring_reg);
  add<gem_reg::rbqph>(nullptr, ring_reg);
  // Priority queue 1 (queues 2 to 7 are declared only when the options ask for them).
  for (std::uint32_t q = 1; q < 8; ++q) {
    if (q >= o_.queues)
      break;
    add_at(gem_reg::q_isr + 4 * (q - 1), isr_read_clear() ? regs::access::rc : regs::access::w1c);
    add_at(gem_reg::q_idr + 4 * (q - 1), regs::access::wo);
    add_at(gem_reg::q_rxqbase + 4 * (q - 1), regs::access::rw, nullptr,
           [](void* c, slot& sl, std::uint64_t v) noexcept {
             if (sl.offset == gem_reg::q_rxqbase)
               self(c).q1_rx_ = static_cast<std::uint32_t>(v);
           });
    add_at(gem_reg::q_txqbase + 4 * (q - 1), regs::access::rw, nullptr,
           [](void* c, slot& sl, std::uint64_t v) noexcept {
             if (sl.offset == gem_reg::q_txqbase)
               self(c).q1_tx_ = static_cast<std::uint32_t>(v);
           });
  }
}

} // namespace vtr::cadence::testing
