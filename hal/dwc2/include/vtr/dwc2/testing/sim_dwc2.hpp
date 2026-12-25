// A register model of the DWC2 host controller in buffer DMA mode, for the driver tests:
// the registers the driver uses as a regs::sim_space (an undeclared offset, a wrong width,
// a read of a write-only or a write of a read-only register is a recorded fault), with the
// side effects of the core's host-mode programming model:
//  - GRSTCTL: a core soft reset (CSFTRST) and the FIFO flushes clear themselves (at once,
//    or never with `reset_sticks`); AHBIDLE reads set;
//  - GINTSTS: CURMODE reads host once GUSBCFG forces it (never with `mode_sticks`);
//    HCHINT and PRTINT follow HAINT and HPRT0's change bits; the other bits clear when
//    written 1. The interrupt line is (GINTSTS & GINTMSK) with GAHBCFG.GLBL_INTR_EN;
//  - HPRT0: CONNSTS while a function is attached; releasing RST resets the function's bus
//    state and sets ENA and ENACHG; CONNDET, ENA, ENACHG and OVRCURRCHG clear when written
//    1 (a 1 written to ENA disables the port, which the driver must never do: recorded);
//  - each host channel: setting HCCHAR.CHENA starts what HCCHAR, HCTSIZ and HCDMA
//    describe; step() moves one packet on each enabled channel to or from the attached
//    usb::testing::function, counting HCTSIZ's PKTCNT and XFERSIZE down and HCDMA up, and
//    halts the channel (CHHLTD with XFERCOMPL, STALL, NAK on an interrupt endpoint,
//    XACTERR or BBLERR) as the core does. NAKs on bulk and control endpoints are retried.
//    Writing CHDIS with CHENA halts the channel at the next step;
//  - GAHBCFG bit 4 as the BCM2835 has it (BCM2835 ARM Peripherals 15.2): without it an IN's
//    bytes are not in memory yet when its channel halts;
//  - each step() is a (micro)frame: HFNUM counts and GINTSTS.SOF is raised. A channel with
//    HCSPLT.SPLTENA does one start or complete split with the TT of the hub that HCSPLT names
//    (sim_tt.hpp) and halts: ACK, NYET, NAK, or how the packet ended. An interrupt endpoint's
//    waits for a microframe of ODDFRM's parity. A full- or low-speed device behind a
//    high-speed hub that is spoken to without a split is a violation.
// The model keeps every endpoint's data toggle as a device does (DATA0 after
// configuration and after CLEAR_FEATURE(ENDPOINT_HALT), flipped by each packet it
// accepts) and records a packet whose PID is not the one expected: the toggle the driver
// tracks is checked by every transfer. A packet to a low-speed device without
// HCCHAR.LSPDDEV (or the reverse) is a recorded violation and a transaction error.
// Faults: `disable_port` (the port disabled with the device attached), `frozen` channels
// (never move, halt or see CHDIS), and the switches below.
//
// DMA addresses are host pointers; every access the model makes is checked against the
// driver's mappings (host_dma), and a violation is recorded. Written from the core's
// host-mode programming model as QEMU's hcd-dwc2.c and the BCM2835's USB documentation
// describe it: it encodes the same reading of the core as the driver, so the driver's
// independent checks are QEMU's raspi3b (kernel_usb_raspi3b_qemu) and, in phase 15, a Pi.
#pragma once

#include <cstring>
#include <map>
#include <span>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/testing/sim_tt.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::dwc2::testing {

// A machine::dma_domain over host memory that keeps the books an IOMMU would, and gives
// the device 32-bit bus addresses (the DWC2's HCDMA is 32 bits; host pointers are not):
// each mapping gets its own range of a 32-bit space, with the pointer's offset within its
// 4 KiB page kept so alignment carries over. The model turns a bus address back into the
// host bytes only through a live mapping of the right direction.
struct host_dma {
  static constexpr bool coherent = true;
  using direction = machine::dma_direction;
  struct entry {
    std::byte* host;
    std::size_t size;
    direction dir;
    std::vector<std::byte> copy; // with `bounce`: what the device sees
  };
  // The device sees only a copy, made at map and written back at unmap, as on a domain that
  // is not coherent: bytes a from_device mapping covers and the device does not write are lost.
  bool bounce = false;
  long live = 0, refused = 0, mismatched = 0;
  long capacity = -1;                  // mappings available (-1: unlimited)
  std::map<std::uint32_t, entry> held; // by bus address
  std::uint32_t next = 0x1000'0000;

  std::expected<dma_addr, machine::dma_error> map(const lease& l, direction d) noexcept {
    if (capacity >= 0 && live >= capacity) {
      ++refused;
      return std::unexpected(machine::dma_error::exhausted);
    }
    const auto r = machine::dma_range(l);
    for (const auto& [bus, e] : held)
      if (e.host == r.data())
        ++mismatched; // mapped twice
    const auto page =
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(r.data()) & 0xfff);
    const std::uint32_t bus = next + page;
    next += static_cast<std::uint32_t>((r.size() + page + 0x1fff) & ~std::size_t{0xfff});
    entry& e = held.emplace(bus, entry{r.data(), r.size(), d, {}}).first->second;
    if (bounce && d == direction::from_device)
      e.copy.assign(r.size(), std::byte{0xd3});
    else if (bounce)
      e.copy.assign(r.begin(), r.end());
    ++live;
    return dma_addr{bus};
  }
  void unmap(const lease& l, direction d) noexcept {
    const auto r = machine::dma_range(l);
    auto it = held.begin();
    while (it != held.end() && it->second.host != r.data())
      ++it;
    if (it == held.end() || it->second.dir != d || it->second.size != r.size())
      ++mismatched;
    if (it != held.end()) {
      if (d != direction::to_device)
        std::copy(it->second.copy.begin(), it->second.copy.end(), it->second.host);
      held.erase(it);
    }
    --live;
  }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte>) noexcept {
    return std::unexpected(machine::dma_error::unaddressable); // the driver uses none
  }
  void unmap_static(std::span<const std::byte>) noexcept {}
  // The host bytes [bus, bus + n) are, if one mapping of direction d covers them.
  std::byte* resolve(std::uint32_t bus, std::size_t n, direction d) noexcept {
    auto it = held.upper_bound(bus);
    if (it == held.begin())
      return nullptr;
    --it;
    entry& e = it->second;
    const std::uint64_t off = bus - it->first;
    if (off + n > e.size || (e.dir != d && e.dir != direction::both))
      return nullptr;
    return (e.copy.empty() ? e.host : e.copy.data()) + off;
  }
};
static_assert(machine::dma_domain<host_dma>);

struct sim_options {
  std::uint32_t snpsid = 0x4f54294a;
  bool external_dma = false; // GHWCFG2 says no internal DMA
  bool reset_sticks = false;
  bool mode_sticks = false;
  bool bcm2835_bus = true; // GAHBCFG bit 4 is the BCM2835's wait for its writes to memory
};

class sim_dwc2 {
public:
  using space = regs::sim_space<24 + 6 * 8>;
  static constexpr unsigned channels = 8;
  using options = sim_options;

  explicit sim_dwc2(host_dma& d, options o = {}) : dma_(&d), o_(o) { declare(); }
  sim_dwc2(const sim_dwc2&) = delete;
  sim_dwc2& operator=(const sim_dwc2&) = delete;

  space s;
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_; // a dma_wmb before each channel enable (tests only)
#endif
  // --- faults ------------------------------------------------------------------------------
  unsigned xacterr_next = 0;      // the next N packets fail with a transaction error
  bool never_halt = false;        // CHDIS is ignored (the channel keeps running)
  unsigned finish_on_disable = 0; // packets a channel still moves after CHDIS
  bool ignore_wlength = false;    // review P13BU-6: a device that answers past wLength
  std::uint32_t frozen = 0;       // channels (bits) that neither move, nor halt, nor see CHDIS
  std::uint8_t busy_control = 0;  // the device at this address NAKs on endpoint 0
  std::uint64_t packets = 0, naks = 0, toggle_mismatches = 0, halts_by_disable = 0;
  unsigned max_enabled = 0;
  std::uint64_t repeats = 0; // split INs with the other data PID than the driver asked for
  tt_model tt;               // the high-speed hubs' transaction translators
  std::uint32_t microframe = bits::hfnum_mask;

  typename space::bus_type bus() noexcept { return s.bus(); }
  void attach(usb::testing::function* f) {
    f_ = f;
    hprt_ |= bits::hprt0_connsts | bits::hprt0_conndet;
  }
  void detach() {
    f_ = nullptr;
    hprt_ = (hprt_ & ~std::uint64_t{bits::hprt0_connsts | bits::hprt0_ena}) | bits::hprt0_conndet |
            bits::hprt0_enachg;
  }
  // The core disables the port with the device still attached (babble or overcurrent on
  // silicon): ENA clears and ENACHG is raised.
  void disable_port() { hprt_ = (hprt_ & ~std::uint64_t{bits::hprt0_ena}) | bits::hprt0_enachg; }
  [[nodiscard]] std::uint64_t port_register() const noexcept { return hprt_; }
  [[nodiscard]] bool irq() const noexcept {
    return (s.peek(dwc2::reg::gahbcfg::offset) & bits::gahbcfg_glbl_intr_en) &&
           (gintsts() & s.peek(dwc2::reg::gintmsk::offset)) != 0;
  }
  [[nodiscard]] bool enabled(unsigned c) const noexcept {
    return (hcchar_[c] & bits::hcchar_chena) != 0;
  }

  // One microframe: a packet on each enabled channel. True if anything moved or halted, or the
  // driver waits for the start of a frame.
  bool step() {
    s.poke(dwc2::reg::hfnum::offset, ++microframe & bits::hfnum_mask);
    s.raise(dwc2::reg::gintsts::offset, bits::gintsts_sof);
    bool any = (s.peek(dwc2::reg::gintmsk::offset) & bits::gintsts_sof) != 0;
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

private:
  using hcchar_r = std::uint32_t;
  static std::uint32_t at(unsigned c, std::uint32_t r) { return dwc2::reg::channel(c, r); }
  struct endpoint_key {
    std::uint8_t address, endpoint;
    bool in;
    auto operator<=>(const endpoint_key&) const = default;
  };
  struct control_state {
    usb::setup_packet setup{};
    usb::testing::bytes response{}, out{};
    std::size_t sent = 0;
    // The function's: an IN's from the SETUP on, an OUT's from the status stage on. While it is
    // nak the core asks again.
    usb::testing::reply answer = usb::testing::reply::nak;
    bool data_done = false; // the data stage is over: the status stage is next
    bool toggle = true;     // the data stage's next PID is DATA1
  };

  std::uint64_t gintsts() const noexcept {
    std::uint64_t v = s.peek(dwc2::reg::gintsts::offset);
    if ((s.peek(dwc2::reg::gusbcfg::offset) & bits::gusbcfg_force_host) && !o_.mode_sticks)
      v |= bits::gintsts_curmode_host;
    if (haint() & s.peek(dwc2::reg::haintmsk::offset))
      v |= bits::gintsts_hchint;
    if (hprt_ & (bits::hprt0_conndet | bits::hprt0_enachg | bits::hprt0_ovrcurrchg))
      v |= bits::gintsts_prtint;
    return v;
  }
  std::uint32_t haint() const noexcept {
    std::uint32_t v = 0;
    for (unsigned c = 0; c < channels; ++c)
      if (s.peek(at(c, dwc2::reg::hcint)) & s.peek(at(c, dwc2::reg::hcintmsk)))
        v |= 1u << c;
    return v;
  }

  void declare() {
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
            sl.value &= ~std::uint64_t{bits::grstctl_csftrst | bits::grstctl_txfflsh |
                                       bits::grstctl_rxfflsh};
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

  void soft_reset() {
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

  void write_port(std::uint64_t w) {
    const std::uint64_t old = hprt_;
    if (w & bits::hprt0_ena)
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
      control_.clear();
    }
    if (w & bits::hprt0_rst)
      v &= ~std::uint64_t{bits::hprt0_ena};
    hprt_ = v;
  }

  void write_hcchar(unsigned c, std::uint64_t w) {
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

  std::optional<tt_route> route_of(unsigned c) {
    if ((hprt_ & bits::hprt0_ena) == 0 || f_ == nullptr)
      return std::nullopt;
    return route_to(*f_, (hcchar_[c] >> bits::hcchar_devaddr_shift) & 0x7f);
  }
  bool needs_split(unsigned c) { return route_of(c).value_or(tt_route{}).port != 0; }
  bool refuse_whole(unsigned c) {
    violations.push_back("a device behind a TT addressed without a split");
    halt(c, bits::hcint_xacterr);
    return true;
  }
  // An IN packet the device sends and nobody keeps: how it answered.
  usb::testing::reply lose_in(const tt_model::packet& k, std::size_t max) {
    usb::testing::bytes data;
    usb::testing::function* f = f_ != nullptr ? f_->find(k.address) : nullptr;
    const auto r = f != nullptr ? f->in(k.endpoint, max, data) : usb::testing::reply::error;
    if (r == usb::testing::reply::ack) {
      bool& toggle = toggles_[endpoint_key{k.address, k.endpoint, true}];
      toggle = !toggle;
    }
    return r;
  }
  // step_channel for one packet of a stage, whose end it cannot tell from HCTSIZ.
  void split_packet(unsigned c, const tt_model::packet& k) {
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

  // One start or complete split on channel c.
  bool step_split(unsigned c) {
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

  void start_split(unsigned c, tt_model::packet k, std::uint8_t hub, bool periodic,
                   std::uint32_t tsiz) {
    ++tt.starts;
    if (tt.lose_starts > 0) {
      --tt.lose_starts;
      halt(c, bits::hcint_xacterr);
      return;
    }
    const std::pair place{k.address, k.endpoint};
    if (periodic) {
      if ((microframe & 7) > 3)
        violations.push_back("an interrupt start split whose frame ends before its answer");
      if (tt.frames.contains(place) && k.in) {
        ++tt.expired;
        lose_in(k, hcchar_[c] & 0x7ff);
      }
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
      tt.run_periodic(k, hub, (hcchar_[c] & bits::hcchar_lspddev) != 0, hcchar_[c] & 0x7ff);
      tt.frames[place] = k;
    } else {
      tt.buffer[hub] = k;
    }
    acknowledge_start(c);
  }
  void acknowledge_start(unsigned c) {
    const bool lost = tt.lose_acks > 0;
    tt.lose_acks -= lost;
    halt(c, lost ? bits::hcint_xacterr : bits::hcint_ack);
  }

  void complete_split(unsigned c, const tt_model::packet& k, std::uint8_t hub, bool periodic,
                      std::uint32_t tsiz) {
    ++tt.completes;
    if (!k.in && (tsiz & bits::hctsiz_xfersize_mask) != 0)
      violations.push_back("a complete split of an OUT with data");
    if (tt.lose_completes > 0) {
      --tt.lose_completes;
      halt(c, bits::hcint_xacterr);
      return;
    }
    const std::pair place{k.address, k.endpoint};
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
    if (periodic && apart > 4) {
      ++tt.expired;
      ++tt.nyets;
      tt.frames.erase(place);
      if (k.in)
        lose_in(k, hcchar_[c] & 0x7ff);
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

  void halt(unsigned c, std::uint32_t why) {
    if (capture_ != nullptr) {
      *capture_ = why;
      return;
    }
    hcchar_[c] &= ~std::uint64_t{bits::hcchar_chena};
    s.raise(at(c, dwc2::reg::hcint), why | bits::hcint_chhltd);
  }

  // The device NAKs: the core asks again by itself.
  bool refuse_control(unsigned c) {
    constexpr std::uint64_t who = std::uint64_t{0x7f} << bits::hcchar_devaddr_shift |
                                  std::uint64_t{0xf} << bits::hcchar_epnum_shift;
    for (unsigned o = 0; o < c; ++o)
      if (enabled(o) && ((hcchar_[o] ^ hcchar_[c]) & who) == 0)
        violations.push_back("two requests at once to one endpoint 0");
    ++naks;
    return false;
  }

  // A data or status stage that the device did not acknowledge. A TT answers STALL for a
  // device that it could not hear (11.17.1).
  bool refuse_stage(unsigned c, usb::testing::reply answer) {
    if (answer == usb::testing::reply::nak)
      return refuse_control(c);
    const bool split = (s.peek(at(c, dwc2::reg::hcsplt)) & bits::hcsplt_spltena) != 0;
    halt(c,
         split || answer == usb::testing::reply::stall ? bits::hcint_stall : bits::hcint_xacterr);
    return true;
  }

  // The device at `addr` did `request`: what that changes outside the function.
  void apply_request(std::uint8_t addr, const usb::setup_packet& request) {
    // CLEAR_FEATURE(ENDPOINT_HALT) restarts the endpoint at DATA0 (9.4.5).
    if (request.request == usb::request::clear_feature &&
        request.request_type == usb::request_type::to_endpoint &&
        request.value == usb::feature_endpoint_halt)
      toggles_[endpoint_key{addr, static_cast<std::uint8_t>(request.index & 0xf),
                            (request.index & 0x80) != 0}] = false;
    if (request.request == usb::request_clear_tt_buffer &&
        request.request_type == (usb::request_type::class_ | usb::request_type::to_other))
      tt.clear(addr, request.value);
  }

  // What a device sent goes to memory. On the BCM2835's bus without the wait, it is still
  // under way when the channel halts: the driver, and so the test, never sees it.
  void store(std::byte* to, const std::byte* from, std::size_t n) {
    if (o_.bcm2835_bus && (s.peek(dwc2::reg::gahbcfg::offset) & bits::gahbcfg_bcm2835_wait) == 0)
      return;
    std::memcpy(to, from, n);
  }

  // One packet of channel c's stage.
  bool step_channel(unsigned c) {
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
    if (mps == 0 || pkts == 0) { // enabled so (recorded then), or parked while it ran
      halt(c, bits::hcint_xacterr);
      return true;
    }
    if (f == nullptr) { // no answer: a transaction error after the core's retries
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
    bool& toggle = toggles_[endpoint_key{addr, ep, in}];
    const std::uint32_t want = toggle ? bits::pid_data1 : bits::pid_data0;
    if (pid != want)
      ++toggle_mismatches;
    if (in) {
      usb::testing::bytes data;
      const auto r = f->in(ep, mps, data);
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
      toggle = !toggle;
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

  host_dma* dma_;
  options o_;
  usb::testing::function* f_ = nullptr;
  std::map<endpoint_key, bool> toggles_;
  std::map<std::uint8_t, control_state> control_;
  std::uint64_t hprt_ = bits::hprt0_pwr;
  std::uint64_t hcchar_[channels]{};
  std::uint32_t* capture_ = nullptr; // where halt() says why, for a packet the TT runs
};

} // namespace vtr::dwc2::testing
