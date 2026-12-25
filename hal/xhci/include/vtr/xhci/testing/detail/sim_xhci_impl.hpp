// The bodies of sim_xhci.hpp's functions. Their declarations and contracts are in
// `../sim_xhci.hpp`, which includes this file at its end; included first, it includes
// sim_xhci.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/xhci/testing/sim_xhci.hpp> // IWYU pragma: keep

namespace vtr::xhci::testing {

inline sim_xhci::sim_xhci(host_dma& dma, options chosen) : dma_(dma), o_(chosen) {
  ports_.resize(chosen.usb3_ports + chosen.usb2_ports);
  for (unsigned i = 0; i < ports_.size(); ++i)
    ports_[i].usb3 = i < chosen.usb3_ports;
  hard_reset();
  cnr_left_ = chosen.cnr_reads;
  bios_owned_ = chosen.legacy;
}

template <class T>
auto sim_xhci::bus_type::read(std::uint32_t off) noexcept -> T {
  if constexpr (sizeof(T) != 4) {
    ++m->faults;
    return 0;
  } else {
    return m->read32(off);
  }
}

template <class T>
void sim_xhci::bus_type::write(std::uint32_t off, T value) noexcept {
  if constexpr (sizeof(T) != 4)
    ++m->faults;
  else
    m->write32(off, value);
}

inline void sim_xhci::attach(unsigned number, usb::testing::hub_model* hub) {
  hubs_[hub] = hub;
  attach(number, static_cast<usb::testing::standard_function*>(hub));
}

inline void sim_xhci::attach(unsigned number, usb::testing::standard_function* device) {
  std_[device] = device;
  attach_function(number, device);
}

inline void sim_xhci::plug(usb::testing::hub_model& hub, std::uint8_t number,
                           usb::testing::standard_function* device) {
  std_[device] = device;
  hub.plug(number, device);
}

inline void sim_xhci::plug(usb::testing::hub_model& hub, std::uint8_t number,
                           usb::testing::hub_model* device) {
  hubs_[device] = device;
  plug(hub, number, static_cast<usb::testing::standard_function*>(device));
}

inline void sim_xhci::attach_function(unsigned number, function* device) {
  port& p = ports_[number - 1];
  p.f = device;
  p.ccs = true;
  p.csc = true;
  if (p.usb3 && (p.pp || !o_.ppc)) { // a USB 3 link trains and enables itself
    p.ped = true;
    p.pec = false;
  }
  port_event(number);
}

inline void sim_xhci::detach(unsigned number) {
  port& p = ports_[number - 1];
  p.f = nullptr;
  p.ccs = false;
  p.csc = true;
  if (p.ped)
    p.pec = true;
  p.ped = false;
  port_event(number);
}

inline void sim_xhci::disable_port(unsigned number) {
  port& p = ports_[number - 1];
  p.ped = false;
  p.pec = true;
  port_event(number);
}

inline bool sim_xhci::irq() const noexcept {
  return (iman_ & bits::iman_ip) && (iman_ & bits::iman_ie) && (usbcmd_ & bits::cmd_inte);
}

inline unsigned sim_xhci::slots_in_use() const noexcept {
  unsigned n = 0;
  for (const auto& s : slots_)
    n += s.enabled;
  return n;
}

inline auto sim_xhci::slot(unsigned id) const -> slot_view {
  if (id == 0 || id > slots_.size())
    return {};
  const auto& s = slots_[id - 1];
  return {s.enabled, s.hub, s.mtt, s.state, s.ports, s.root_port, s.tt_slot, s.tt_port, s.route};
}

inline unsigned sim_xhci::endpoint_state(unsigned id, unsigned dci) const {
  return id >= 1 && id <= slots_.size() ? slots_[id - 1].ep[dci].state : 0;
}

inline std::uint64_t sim_xhci::dequeue(unsigned id, unsigned dci) const {
  return id >= 1 && id <= slots_.size() ? slots_[id - 1].ep[dci].deq : 0;
}

inline void sim_xhci::release_commands() {
  hang_commands = false;
  run_commands();
}

inline bool sim_xhci::endpoint_enabled(unsigned id, unsigned dci) const {
  return endpoint_state(id, dci) != ep_ctx::disabled;
}

inline bool sim_xhci::step() {
  bool any = false;
  for (unsigned n = 1; n <= ports_.size(); ++n) {
    port& p = ports_[n - 1];
    if (p.resetting) {
      p.resetting = false;
      p.pr = false;
      if (p.f != nullptr) {
        p.f->bus_reset();
        p.ped = true;
      }
      p.prc = true;
      port_event(n);
      any = true;
    }
  }
  if (!running() || !bus_master)
    return any;
  late.step([&](unsigned id, unsigned dci) { start(id, dci); });
  for (unsigned id = 1; id <= slots_.size(); ++id) {
    auto& s = slots_[id - 1];
    if (!s.enabled)
      continue;
    for (unsigned d = 1; d < 32; ++d)
      if (s.ep[d].state == ep_ctx::running && s.ep[d].kicked)
        any |= run_endpoint(id, d);
  }
  return any;
}

template <class T>
auto sim_xhci::load(std::uint64_t a) -> T {
  T v{};
  if (std::byte* p = dma_.reach(a, sizeof(T), false))
    std::memcpy(&v, p, sizeof(T));
  else
    violation("read outside a mapping");
  return v;
}

template <class T>
void sim_xhci::store(std::uint64_t a, T v) {
  if (std::byte* p = dma_.reach(a, sizeof(T), true))
    std::memcpy(p, &v, sizeof(T));
  else
    violation("write outside a mapping");
}

inline void sim_xhci::store_bytes(std::uint64_t a, std::span<const std::byte> b) {
  if (b.empty())
    return;
  if (std::byte* p = dma_.reach(a, b.size(), true))
    std::memcpy(p, b.data(), b.size());
  else
    violation("data written outside a mapping");
}

inline bytes sim_xhci::load_bytes(std::uint64_t a, std::size_t n) {
  bytes b(n);
  if (n == 0)
    return b;
  if (std::byte* p = dma_.reach(a, n, false))
    std::memcpy(b.data(), p, n);
  else
    violation("data read outside a mapping");
  return b;
}

inline void sim_xhci::hard_reset() {
  usbcmd_ = 0;
  usbsts_ = bits::sts_hch | bits::sts_cnr;
  config_ = 0;
  dcbaap_ = 0;
  crcr_lo_ = 0;
  cmd_ptr_ = 0;
  cmd_ccs_ = true;
  crr_ = false;
  iman_ = 0;
  imod_ = 0;
  erstsz_ = 0;
  erstba_ = 0;
  erdp_ = 0;
  seg_base_ = 0;
  seg_size_ = 0;
  ev_enq_ = 0;
  ev_pcs_ = true;
  late.reset();
  for (auto& s : slots_)
    s = slot_state{};
  slots_.resize(o_.slots);
  for (auto& p : ports_) {
    p.pp = !o_.ppc;
    p.ped = p.usb3 && p.ccs && p.pp;
    p.pr = p.resetting = false;
    p.csc = p.ccs;
    p.pec = p.prc = false;
  }
}

inline std::uint32_t sim_xhci::ext_read(std::uint32_t off) {
  // [legacy: 8 bytes] [USB 3 protocol: 16] [USB 2 protocol: 16 + PSIs]
  std::uint32_t at = xecp;
  if (o_.legacy) {
    if (off == at)
      return ext::legacy | (2u << 8) | (bios_owned_ ? ext::bios_owned : 0) |
             (os_owned_ ? ext::os_owned : 0);
    if (off == at + 4)
      return legctl_;
    at += 8;
  }
  const unsigned psic = o_.custom_psi ? 3 : 0;
  if (off == at)
    return ext::protocol | (4u << 8) | (0x00u << 16) | (3u << 24);
  if (off == at + 4)
    return 0x20425355; // "USB "
  if (off == at + 8)
    return 1u | (o_.usb3_ports << 8);
  if (off == at + 12)
    return 0;
  at += 16;
  if (off == at)
    return ext::protocol | (0u << 8) | (0x00u << 16) | (2u << 24);
  if (off == at + 4)
    return 0x20425355;
  if (off == at + 8)
    return (o_.usb3_ports + 1) | (o_.usb2_ports << 8) | (psic << 28);
  if (off == at + 12)
    return 0;
  if (psic != 0) {
    // PSIV 5: 12 Mb/s, 6: 1.5 Mb/s (1500 Kb/s), 7: 480 Mb/s.
    if (off == at + 16)
      return 5u | (2u << 4) | (12u << 16);
    if (off == at + 20)
      return 6u | (1u << 4) | (1500u << 16);
    if (off == at + 24)
      return 7u | (2u << 4) | (480u << 16);
  }
  ++faults;
  return 0;
}

inline void sim_xhci::ext_write(std::uint32_t off, std::uint32_t v) {
  if (!o_.legacy) {
    ++faults;
    return;
  }
  if (off == xecp) {
    os_owned_ = (v & ext::os_owned) != 0;
    if (!(v & ext::bios_owned) && !bios_keeps)
      bios_owned_ = false;
    if (os_owned_ && !bios_keeps)
      bios_owned_ = false; // the firmware lets go at once
  } else if (off == xecp + 4) {
    legctl_ = v & ~ext::legctl_smi_status & 0xffff; // the status bits are RW1C
  } else {
    ++faults;
  }
}

inline unsigned sim_xhci::psiv_of(const function& f) const {
  if (o_.custom_psi) {
    switch (f.speed) {
    case usb::speed::low:
      return 6;
    case usb::speed::high:
      return 7;
    case usb::speed::super:
      return 4;
    default:
      return 5;
    }
  }
  return default_psiv(f.speed);
}

inline std::uint32_t sim_xhci::portsc_value(unsigned n) const {
  const port& p = ports_[n - 1];
  std::uint32_t v = 0;
  v |= p.ccs ? bits::portsc_ccs : 0;
  v |= p.ped ? bits::portsc_ped : 0;
  v |= p.pr ? bits::portsc_pr : 0;
  v |= p.pp ? bits::portsc_pp : 0;
  if (p.f != nullptr)
    v |= psiv_of(*p.f) << bits::portsc_speed_shift;
  v |= p.csc ? bits::portsc_csc : 0;
  v |= p.pec ? bits::portsc_pec : 0;
  v |= p.prc ? bits::portsc_prc : 0;
  return v;
}

inline std::uint32_t sim_xhci::read32(std::uint32_t off) {
  const std::uint32_t op0 = caplength;
  if (off < caplength) {
    switch (off) {
    case cap::caplength:
      return caplength | (std::uint32_t{o_.version} << 16);
    case cap::hcsparams1:
      return o_.slots | (o_.interrupters << 8) | (static_cast<std::uint32_t>(ports_.size()) << 24);
    case cap::hcsparams2: {
      const unsigned sp = o_.scratchpads;
      return (2u << 4) | ((sp >> 5) << 21) | ((sp & 0x1f) << 27);
    }
    case cap::hcsparams3:
      return 0;
    case cap::hccparams1:
      return (o_.ac64 ? bits::hcc_ac64 : 0) | (o_.csz ? bits::hcc_csz : 0) |
             (o_.ppc ? bits::hcc_ppc : 0) | ((xecp / 4) << 16);
    case cap::dboff:
      return doorbells;
    case cap::rtsoff:
      return runtime;
    case cap::hccparams2:
      return 0;
    default:
      return ext_read(off);
    }
  }
  if (off >= op0 + op::ports && off < op0 + op::ports + 0x10 * ports_.size()) {
    const unsigned n = (off - op0 - op::ports) / 0x10 + 1;
    if ((off - op0 - op::ports) % 0x10 == 0)
      return portsc_value(n);
    return 0; // PORTPMSC, PORTLI, PORTHLPMC
  }
  switch (off - op0) {
  case op::usbcmd:
    return usbcmd_;
  case op::usbsts:
    if ((usbsts_ & bits::sts_cnr) && !cnr_sticks && cnr_left_ > 0 && --cnr_left_ == 0)
      usbsts_ &= ~bits::sts_cnr;
    if (!(usbcmd_ & bits::cmd_run) && !halt_sticks) // halts by the next look at it
      usbsts_ |= bits::sts_hch;
    return usbsts_;
  case op::pagesize:
    return o_.pagesize;
  case op::dnctrl:
    return 0;
  case op::crcr:
    return crr_ ? static_cast<std::uint32_t>(bits::crcr_crr) : 0;
  case op::crcr + 4:
    return 0;
  case op::dcbaap:
    return static_cast<std::uint32_t>(dcbaap_);
  case op::dcbaap + 4:
    return static_cast<std::uint32_t>(dcbaap_ >> 32);
  case op::config:
    return config_;
  default:
    break;
  }
  if (off >= runtime && off < runtime + 0x20 + 0x20 * o_.interrupters) {
    if (off == runtime + rt::mfindex)
      return 0;
    const std::uint32_t r = (off - runtime - rt::interrupter);
    if (r >= 0x20) // only interrupter 0 is used
      return 0;
    switch (r) {
    case rt::iman:
      return iman_;
    case rt::imod:
      return imod_;
    case rt::erstsz:
      return erstsz_;
    case rt::erstba:
      return static_cast<std::uint32_t>(erstba_);
    case rt::erstba + 4:
      return static_cast<std::uint32_t>(erstba_ >> 32);
    case rt::erdp:
      return static_cast<std::uint32_t>(erdp_);
    case rt::erdp + 4:
      return static_cast<std::uint32_t>(erdp_ >> 32);
    default:
      return 0;
    }
  }
  if (off >= doorbells && off < doorbells + 4 * (o_.slots + 1))
    return 0;
  ++faults;
  return 0;
}

inline void sim_xhci::write32(std::uint32_t off, std::uint32_t v) {
  const std::uint32_t op0 = caplength;
  if (off < caplength) {
    if (off >= xecp)
      ext_write(off, v);
    else
      ++faults; // capability registers are read-only
    return;
  }
  if (off >= op0 + op::ports && off < op0 + op::ports + 0x10 * ports_.size()) {
    const unsigned n = (off - op0 - op::ports) / 0x10 + 1;
    if ((off - op0 - op::ports) % 0x10 == 0)
      write_portsc(n, v);
    return;
  }
  switch (off - op0) {
  case op::usbcmd:
    write_usbcmd(v);
    return;
  case op::usbsts:
    usbsts_ &= ~(v & bits::sts_w1c);
    return;
  case op::dnctrl:
    return;
  case op::crcr:
    crcr_lo_ = v;
    return;
  case op::crcr + 4:
    if (!crr_) {
      cmd_ptr_ = ((std::uint64_t{v} << 32) | crcr_lo_) & ~std::uint64_t{63};
      cmd_ccs_ = (crcr_lo_ & bits::crcr_rcs) != 0;
    }
    if (crcr_lo_ & (bits::crcr_ca | bits::crcr_cs))
      violation("command ring stopped or aborted");
    return;
  case op::dcbaap:
    dcbaap_ = (dcbaap_ & ~std::uint64_t{0xffffffff}) | (v & ~63u);
    return;
  case op::dcbaap + 4:
    dcbaap_ = (dcbaap_ & 0xffffffff) | (std::uint64_t{v} << 32);
    return;
  case op::config:
    if (running())
      violation("CONFIG written while running");
    config_ = v & 0x3ff;
    if ((config_ & 0xff) > o_.slots)
      violation("MaxSlotsEn above MaxSlots");
    return;
  default:
    break;
  }
  if (off >= runtime && off < runtime + 0x20 + 0x20 * o_.interrupters) {
    const std::uint32_t r = off - runtime - rt::interrupter;
    if (off < runtime + rt::interrupter || r >= 0x20) {
      ++faults;
      return;
    }
    switch (r) {
    case rt::iman:
      iman_ = (iman_ & bits::iman_ip & ~(v & bits::iman_ip)) | (v & bits::iman_ie);
      return;
    case rt::imod:
      imod_ = v;
      return;
    case rt::erstsz:
      erstsz_ = v & 0xffff;
      return;
    case rt::erstba:
      erstba_ = (erstba_ & ~std::uint64_t{0xffffffff}) | (v & ~63u);
      return;
    case rt::erstba + 4:
      erstba_ = (erstba_ & 0xffffffff) | (std::uint64_t{v} << 32);
      start_event_ring();
      return;
    case rt::erdp: {
      const bool clear = (v & bits::erdp_ehb) != 0;
      erdp_ = (erdp_ & ~std::uint64_t{0xffffffff}) | (v & ~0xfu) |
              (clear ? 0 : (erdp_ & bits::erdp_ehb));
      return;
    }
    case rt::erdp + 4:
      erdp_ = (erdp_ & 0xffffffff) | (std::uint64_t{v} << 32);
      return;
    default:
      return;
    }
  }
  if (off >= doorbells && off < doorbells + 4 * (o_.slots + 1)) {
    ring_doorbell((off - doorbells) / 4, v & 0xff);
    return;
  }
  ++faults;
}

inline void sim_xhci::write_usbcmd(std::uint32_t v) {
  if (v & bits::cmd_hcrst) {
    if (running())
      violation("HCRST while running");
    hard_reset();
    cnr_left_ = o_.cnr_reads;
    usbcmd_ = hcrst_sticks ? bits::cmd_hcrst : 0;
    return;
  }
  const bool was = (usbcmd_ & bits::cmd_run) != 0;
  usbcmd_ = v & (bits::cmd_run | bits::cmd_inte | bits::cmd_hsee);
  if (!was && (v & bits::cmd_run)) {
    if (dcbaap_ == 0 || cmd_ptr_ == 0 || seg_base_ == 0)
      violation("run without DCBAA, command ring or event ring");
    if (!check_scratchpads()) {
      usbsts_ |= bits::sts_hce;
      return;
    }
    if (!halt_sticks)
      usbsts_ &= ~bits::sts_hch;
    for (unsigned n = 1; n <= ports_.size(); ++n)
      if (ports_[n - 1].csc)
        port_event(n);
  }
}

inline bool sim_xhci::check_scratchpads() {
  if (o_.scratchpads == 0)
    return true;
  const auto array = load<std::uint64_t>(dcbaap_);
  if (array == 0 || array % 64) {
    violation("no scratchpad buffer array");
    return false;
  }
  std::map<std::uint64_t, unsigned> given;
  for (unsigned i = 0; i < o_.scratchpads; ++i) {
    const auto page = load<std::uint64_t>(array + 8 * i);
    if (page == 0 || page % 4096 || dma_.reach(page, 4096, true) == nullptr) {
      violation("a scratchpad page that is not a mapped, aligned page");
      return false;
    }
    if (!given.emplace(page, i).second)
      violation("one page given as two scratchpads");
  }
  return true;
}

inline void sim_xhci::write_portsc(unsigned n, std::uint32_t v) {
  port& p = ports_[n - 1];
  if ((v & bits::portsc_ped) && (p.usb3 || (v & (bits::portsc_changes | bits::portsc_pr))))
    violation("PED written 1 by a write that is not for disabling a USB 2 port");
  p.ped = p.ped && !(v & bits::portsc_ped);
  if (o_.ppc)
    p.pp = (v & bits::portsc_pp) != 0;
  else if (!(v & bits::portsc_pp))
    violation("PP written 0 without port power control");
  if (v & bits::portsc_csc)
    p.csc = false;
  if (v & bits::portsc_pec)
    p.pec = false;
  if (v & bits::portsc_prc)
    p.prc = false;
  if ((v & bits::portsc_pr) && p.pp) {
    p.pr = true;
    p.ped = false;
    p.resetting = true; // ends at the next step()
  }
  if (p.usb3 && p.ccs && p.pp && !p.pr && !p.ped && o_.ppc) {
    p.ped = true; // powered now: the link trains
    p.csc = true;
    port_event(n);
  }
}

inline void sim_xhci::port_event(unsigned n) {
  if (!running())
    return;
  usbsts_ |= bits::sts_pcd;
  trb e{std::uint64_t{n} << 24, std::uint32_t{cc::success} << 24,
        ctl::type(trb_type::port_status_change)};
  post(e);
}

inline void sim_xhci::start_event_ring() {
  if (erstsz_ < 1) {
    violation("ERSTSZ 0");
    return;
  }
  seg_base_ = load<std::uint64_t>(erstba_);
  seg_size_ = load<std::uint32_t>(erstba_ + 8) & 0xffff;
  if (seg_size_ < 16 || seg_size_ > 4096 || seg_base_ % 64)
    violation("event ring segment size or alignment");
  ev_enq_ = 0;
  ev_pcs_ = true;
}

inline void sim_xhci::post(trb t) {
  if (seg_base_ == 0 || seg_size_ == 0 || !bus_master)
    return;
  const unsigned deq = static_cast<unsigned>(((erdp_ & ~std::uint64_t{0xf}) - seg_base_) / 16);
  if ((ev_enq_ + 1) % seg_size_ == deq % seg_size_) {
    violation("event ring full");
    return;
  }
  t.control = (t.control & ~ctl::cycle) | (ev_pcs_ ? ctl::cycle : 0);
  store<trb>(seg_base_ + 16 * ev_enq_, t);
  ++events_posted;
  if (++ev_enq_ == seg_size_) {
    ev_enq_ = 0;
    ev_pcs_ = !ev_pcs_;
  }
  erdp_ |= bits::erdp_ehb;
  iman_ |= bits::iman_ip;
  usbsts_ |= bits::sts_eint;
}

inline void sim_xhci::transfer_event(unsigned id, unsigned dci, std::uint64_t ptr,
                                     std::uint8_t code, std::uint32_t residue) {
  post({ptr, (std::uint32_t{code} << 24) | (residue & 0xffffff),
        ctl::type(trb_type::transfer_event) | ctl::slot(static_cast<std::uint8_t>(id)) |
            ctl::endpoint(static_cast<std::uint8_t>(dci))});
}

inline void sim_xhci::completion(std::uint64_t ptr, std::uint8_t code, unsigned id) {
  post({ptr, std::uint32_t{code} << 24,
        ctl::type(trb_type::command_completion) | ctl::slot(static_cast<std::uint8_t>(id))});
}

inline void sim_xhci::ring_doorbell(unsigned target, unsigned value) {
  ++doorbells_rung;
#if defined(VTR_BARRIER_TRACE)
  if (!ordering_.ordered()) // decision 0095
    violation("doorbell with no dma_wmb since the last one");
#endif
  if (target == 0) {
    if (value != 0)
      violation("command doorbell with a nonzero target");
    if (!hang_commands)
      run_commands();
    return;
  }
  if (target > slots_.size() || !slots_[target - 1].enabled || value == 0 || value > 31) {
    violation("doorbell for no slot or endpoint");
    return;
  }
  if (slots_[target - 1].ep[value].state != ep_ctx::stopped || !late.holds(target, value))
    start(target, value);
}

inline void sim_xhci::start(unsigned id, unsigned dci) {
  endpoint& e = slots_[id - 1].ep[dci];
  if (e.state == ep_ctx::stopped)
    e.state = ep_ctx::running;
  if (e.state == ep_ctx::running)
    e.kicked = true;
  write_endpoint(id, dci);
}

inline void sim_xhci::run_commands() {
  if (!running() || !bus_master)
    return;
  crr_ = true;
  for (int guard = 0; guard < 256; ++guard) {
    trb t = load_trb(cmd_ptr_);
    if (((t.control & ctl::cycle) != 0) != cmd_ccs_)
      break;
    const std::uint8_t type = ctl::type_of(t.control);
    if (type == trb_type::link) {
      cmd_ptr_ = t.parameter & ~std::uint64_t{63};
      if (t.control & ctl::toggle_cycle)
        cmd_ccs_ = !cmd_ccs_;
      continue;
    }
    const std::uint64_t at = cmd_ptr_;
    cmd_ptr_ += 16;
    ++commands;
    ++command_counts[type];
    std::uint8_t id = static_cast<std::uint8_t>(t.control >> 24);
    std::uint8_t code = cc::success;
    if (auto f = fail_next.find(type); f != fail_next.end()) {
      code = f->second;
      fail_next.erase(f);
      completion(at, code, id);
      continue;
    }
    code = execute(type, t, id);
    completion(at, code, id);
  }
}

inline std::uint8_t sim_xhci::execute(std::uint8_t type, const trb& t, std::uint8_t& id) {
  const unsigned dci = (t.control >> 16) & 0x1f;
  if (type == trb_type::enable_slot) {
    for (unsigned i = 1; i <= (config_ & 0xff) && i <= slots_.size(); ++i)
      if (!slots_[i - 1].enabled) {
        slots_[i - 1] = slot_state{};
        slots_[i - 1].enabled = true;
        id = static_cast<std::uint8_t>(i);
        return cc::success;
      }
    id = 0;
    return cc::no_slots;
  }
  if (type == trb_type::no_op_command)
    return cc::success;
  if (id == 0 || id > slots_.size() || !slots_[id - 1].enabled)
    return cc::slot_not_enabled;
  slot_state& s = slots_[id - 1];
  switch (type) {
  case trb_type::disable_slot:
    late.forget(id);
    s = slot_state{};
    return cc::success;
  case trb_type::address_device:
    return address_device(id, t.parameter, (t.control & ctl::bsr) != 0);
  case trb_type::configure_endpoint:
    return configure(id, t.parameter, (t.control & ctl::dc) != 0);
  case trb_type::evaluate_context:
    return evaluate(id, t.parameter);
  case trb_type::reset_endpoint: {
    if (dci == 0 || s.ep[dci].state == ep_ctx::disabled)
      return cc::endpoint_not_enabled;
    endpoint& e = s.ep[dci];
    if (e.state != ep_ctx::halted)
      return cc::context_state;
    // After a STALL the device restarts at DATA0 once its halt is cleared, so the
    // controller must too (TSP clear, 4.6.8); after a bus error neither moved (TSP set).
    if (e.halt_code == cc::stall && (t.control & ctl::tsp))
      violation("Reset Endpoint keeps the toggle after a STALL");
    if (e.halt_code != cc::stall && !(t.control & ctl::tsp))
      violation("Reset Endpoint drops the toggle after a bus error");
    e.state = ep_ctx::stopped;
    if (!(t.control & ctl::tsp))
      e.host_toggle = false;
    e.kicked = false;
    write_endpoint(id, dci);
    return cc::success;
  }
  case trb_type::stop_endpoint: {
    if (dci == 0 || s.ep[dci].state == ep_ctx::disabled)
      return cc::endpoint_not_enabled;
    endpoint& e = s.ep[dci];
    if (e.state != ep_ctx::running) {
      if (strict_stop) {
        if (late.starts_after_stop(id, dci))
          start(id, dci);
        return cc::context_state;
      }
      e.state = ep_ctx::stopped;
      write_endpoint(id, dci);
      return cc::success;
    }
    const trb at = load_trb(e.deq);
    if (((at.control & ctl::cycle) != 0) == e.ccs && ctl::type_of(at.control) != trb_type::link) {
      if (e.started) {
        const std::uint32_t len = at.status & 0x1ffff;
        transfer_event(id, dci, e.deq, cc::stopped, len - std::min(len, e.off));
      } else {
        transfer_event(id, dci, e.deq, cc::stopped_length_invalid, 0);
      }
    }
    e.state = ep_ctx::stopped;
    e.kicked = false;
    write_endpoint(id, dci);
    return cc::success;
  }
  case trb_type::set_tr_dequeue: {
    if (dci == 0 || s.ep[dci].state == ep_ctx::disabled)
      return cc::endpoint_not_enabled;
    endpoint& e = s.ep[dci];
    if (e.state != ep_ctx::stopped && e.state != ep_ctx::error)
      return cc::context_state;
    const std::uint64_t p = t.parameter & ~std::uint64_t{0xf};
    if (dma_.reach(p, 16, false) == nullptr)
      violation("Set TR Dequeue Pointer outside a mapping");
    e.deq = p;
    e.ccs = (t.parameter & 1) != 0;
    e.off = 0;
    e.started = false;
    write_endpoint(id, dci);
    return cc::success;
  }
  default:
    violation("unknown command");
    return cc::trb;
  }
}

inline std::array<std::uint32_t, 5> sim_xhci::input_dwords(std::uint64_t in, unsigned index) {
  std::array<std::uint32_t, 5> d{};
  for (unsigned i = 0; i < 5; ++i)
    d[i] = load<std::uint32_t>(in + std::uint64_t{index} * stride() + 4 * i);
  return d;
}

inline function* sim_xhci::find(unsigned root_port, std::uint32_t route) {
  if (root_port == 0 || root_port > ports_.size())
    return nullptr;
  const port& p = ports_[root_port - 1];
  if (!p.ped || p.f == nullptr)
    return nullptr;
  function* f = p.f;
  for (unsigned tier = 0; tier < 5; ++tier) {
    const unsigned hp = (route >> (4 * tier)) & 0xf;
    if (hp == 0)
      break;
    const auto it = hubs_.find(f);
    if (it == hubs_.end() || hp > usb::hub_max_ports)
      return nullptr;
    auto* h = it->second;
    const auto& hport = h->port_[hp];
    if (hport.child == nullptr || !hport.enabled || !hport.powered)
      return nullptr;
    f = hport.child;
  }
  return f;
}

inline auto sim_xhci::parent_hub(unsigned self, unsigned root_port, std::uint32_t route,
                                 unsigned& hub_port) -> slot_state* {
  unsigned tiers = 0;
  while (tiers < 5 && ((route >> (4 * tiers)) & 0xf) != 0)
    ++tiers;
  if (tiers == 0)
    return nullptr;
  hub_port = (route >> (4 * (tiers - 1))) & 0xf;
  const std::uint32_t up = route & ((1u << (4 * (tiers - 1))) - 1);
  for (unsigned i = 0; i < slots_.size(); ++i)
    if (i + 1 != self && slots_[i].enabled && slots_[i].state >= slot_ctx::default_ &&
        slots_[i].root_port == root_port && slots_[i].route == up)
      return &slots_[i];
  return nullptr;
}

inline std::uint8_t sim_xhci::address_device(std::uint8_t id, std::uint64_t in, bool bsr) {
  address_commands.emplace_back(id, bsr);
  slot_state& s = slots_[id - 1];
  if (!bsr && s.state >= slot_ctx::addressed)
    return cc::context_state;
  const auto control = input_dwords(in, 0);
  if ((control[1] & 3) != 3)
    violation("Address Device without A0 and A1");
  const auto sc = input_dwords(in, 1), e0 = input_dwords(in, 2);
  const std::uint32_t route = sc[0] & 0xfffff;
  const unsigned psiv = (sc[0] >> 20) & 0xf, root = (sc[1] >> 16) & 0xff;
  function* f = find(root, route);
  if (f == nullptr)
    return cc::transaction;
  for (unsigned i = 0; i < slots_.size(); ++i)
    if (i + 1 != id && slots_[i].enabled && slots_[i].f == f &&
        slots_[i].state != slot_ctx::enabled) {
      violation("two slots for one device");
      return cc::trb;
    }
  if (psiv != psiv_of(*f))
    violation("slot speed is not the device's");
  unsigned hub_port = 0;
  if (route != 0) {
    slot_state* h = parent_hub(id, root, route, hub_port);
    if (h == nullptr || !h->hub || h->ports < hub_port)
      violation("a device behind a hub whose slot is not marked a hub");
    const bool needs_tt = (f->speed == usb::speed::low || f->speed == usb::speed::full);
    if (h != nullptr && needs_tt && h->f != nullptr && h->f->speed == usb::speed::high) {
      const unsigned hub_id = static_cast<unsigned>(h - slots_.data()) + 1;
      if ((sc[2] & 0xff) != hub_id || ((sc[2] >> 8) & 0xff) != hub_port)
        violation("no TT fields for a full- or low-speed device behind a high-speed hub");
    }
  }
  const std::uint16_t mps = static_cast<std::uint16_t>(e0[1] >> 16);
  const std::uint16_t want = f->speed == usb::speed::high    ? 64
                             : f->speed == usb::speed::super ? 512
                             : f->speed == usb::speed::low   ? 8
                                                             : 0;
  if (bsr && want != 0 && mps != want)
    violation("EP0 packet size not the speed's default");
  if (!bsr && mps != f->max_packet0)
    violation("EP0 packet size not the device's");
  if (((e0[1] >> 3) & 7) != ep_ctx::control)
    violation("EP0 context not a control endpoint");
  s.ctx = load<std::uint64_t>(dcbaap_ + 8 * id);
  if (s.ctx == 0 || dma_.reach(s.ctx, 32 * stride(), true) == nullptr)
    violation("no device context for the slot");
  if (bytes none; !bsr) { // the controller sends SET_ADDRESS, to address 0
    if (f->address != 0 || f->control(usb::set_address(id), {}, none) != reply::ack)
      return cc::transaction;
    f->after_status();
  }
  s.f = f;
  s.root_port = root;
  s.route = route;
  s.psiv = psiv;
  s.tt_slot = sc[2] & 0xff;
  s.tt_port = (sc[2] >> 8) & 0xff;
  endpoint& ep0 = s.ep[1];
  ep0 = endpoint{};
  ep0.state = ep_ctx::running;
  ep0.type = ep_ctx::control;
  ep0.mps = mps;
  ep0.deq = (std::uint64_t{e0[3]} << 32 | e0[2]) & ~std::uint64_t{0xf};
  ep0.ccs = (e0[2] & 1) != 0;
  s.state = bsr ? slot_ctx::default_ : slot_ctx::addressed;
  write_slot(id);
  write_endpoint(id, 1);
  return cc::success;
}

inline std::uint8_t sim_xhci::configure(std::uint8_t id, std::uint64_t in, bool dc) {
  slot_state& s = slots_[id - 1];
  if (s.state < slot_ctx::addressed)
    return cc::context_state;
  if (dc) {
    for (unsigned d = 2; d < 32; ++d)
      s.ep[d] = endpoint{};
    s.state = slot_ctx::addressed;
    write_slot(id);
    return cc::success;
  }
  const auto control = input_dwords(in, 0);
  const std::uint32_t drop = control[0], add = control[1];
  if (drop & 3 || add & 2)
    violation("Configure Endpoint dropping or adding EP0 or the slot");
  unsigned entries = s.entries;
  if (add & 1) {
    const auto sc = input_dwords(in, 1);
    s.hub = (sc[0] >> 26) & 1;
    s.mtt = (sc[0] >> 25) & 1;
    s.ports = sc[1] >> 24;
    entries = sc[0] >> 27;
  }
  for (unsigned d = 2; d < 32; ++d)
    if (drop & (1u << d)) {
      s.ep[d] = endpoint{};
      write_endpoint(id, d);
    }
  for (unsigned d = 2; d < 32; ++d) {
    if (!(add & (1u << d)))
      continue;
    if (d > entries)
      violation("Context Entries below an added endpoint");
    if (s.ep[d].state != ep_ctx::disabled) // (one dropped by this command is disabled here)
      violation("an endpoint added that is enabled and not dropped");
    const auto c = input_dwords(in, 1 + d);
    endpoint e;
    e.type = (c[1] >> 3) & 7;
    e.mps = static_cast<std::uint16_t>(c[1] >> 16);
    e.deq = (std::uint64_t{c[3]} << 32 | c[2]) & ~std::uint64_t{0xf};
    e.ccs = (c[2] & 1) != 0;
    e.state = ep_ctx::running;
    if (e.type == 0 || e.mps == 0 || dma_.reach(e.deq, 16, false) == nullptr)
      violation("an endpoint context without a type, packet size or ring");
    s.ep[d] = e;
    write_endpoint(id, d);
  }
  s.entries = entries;
  bool any = false;
  for (unsigned d = 2; d < 32; ++d)
    any |= s.ep[d].state != ep_ctx::disabled;
  s.state = any ? slot_ctx::configured : slot_ctx::addressed;
  write_slot(id);
  return cc::success;
}

inline std::uint8_t sim_xhci::evaluate(std::uint8_t id, std::uint64_t in) {
  slot_state& s = slots_[id - 1];
  const auto control = input_dwords(in, 0);
  if (control[1] & 2) {
    const auto e0 = input_dwords(in, 2);
    s.ep[1].mps = static_cast<std::uint16_t>(e0[1] >> 16);
    write_endpoint(id, 1);
  }
  return cc::success;
}

inline void sim_xhci::write_slot(unsigned id) {
  slot_state& s = slots_[id - 1];
  if (s.ctx == 0)
    return;
  store<std::uint32_t>(s.ctx, (s.route & 0xfffff) | (s.psiv << 20) | (s.mtt ? 1u << 25 : 0) |
                                  (s.hub ? 1u << 26 : 0) | (s.entries << 27));
  store<std::uint32_t>(s.ctx + 4, (s.root_port << 16) | (s.ports << 24));
  store<std::uint32_t>(s.ctx + 12, (s.state << 27) | (s.state >= slot_ctx::addressed ? id : 0));
}

inline void sim_xhci::write_endpoint(unsigned id, unsigned dci) {
  slot_state& s = slots_[id - 1];
  if (s.ctx == 0)
    return;
  const endpoint& e = s.ep[dci];
  const std::uint64_t at = s.ctx + std::uint64_t{dci} * stride();
  store<std::uint32_t>(at, e.state);
  store<std::uint32_t>(at + 4, (std::uint32_t{e.type} << 3) | (std::uint32_t{e.mps} << 16));
  store<std::uint32_t>(at + 8, static_cast<std::uint32_t>(e.deq) | (e.ccs ? 1 : 0));
  store<std::uint32_t>(at + 12, static_cast<std::uint32_t>(e.deq >> 32));
}

inline bool sim_xhci::current(endpoint& e, trb& t) {
  for (int guard = 0; guard < 4; ++guard) {
    t = load_trb(e.deq);
    if (((t.control & ctl::cycle) != 0) != e.ccs)
      return false;
    if (ctl::type_of(t.control) != trb_type::link)
      return true;
    e.deq = t.parameter & ~std::uint64_t{0xf};
    if (t.control & ctl::toggle_cycle)
      e.ccs = !e.ccs;
  }
  violation("a ring of link TRBs");
  return false;
}

inline auto sim_xhci::gather(endpoint& e, bool control) -> std::vector<td_trb> {
  std::vector<td_trb> out;
  std::uint64_t at = e.deq;
  bool ccs = e.ccs;
  for (int guard = 0; guard < 80; ++guard) {
    trb t = load_trb(at);
    if (((t.control & ctl::cycle) != 0) != ccs)
      break;
    if (ctl::type_of(t.control) == trb_type::link) {
      // A link inside a chained run of TRBs carries the chain bit (4.11.5.1).
      if (!out.empty() && (out.back().t.control & ctl::chain) && !(t.control & ctl::chain))
        violation("a link TRB inside a TD without its chain bit");
      at = t.parameter & ~std::uint64_t{0xf};
      if (t.control & ctl::toggle_cycle)
        ccs = !ccs;
      continue;
    }
    out.push_back({at, t});
    at += 16;
    const std::uint8_t ty = ctl::type_of(t.control);
    if (control ? ty == trb_type::status : !(t.control & ctl::chain))
      break;
  }
  return out;
}

inline void sim_xhci::skip_past(endpoint& e, const std::vector<td_trb>& td) {
  if (td.empty())
    return;
  for (int guard = 0; guard < 80 && e.deq != td.back().at; ++guard) {
    trb t = load_trb(e.deq);
    if (ctl::type_of(t.control) == trb_type::link) {
      e.deq = t.parameter & ~std::uint64_t{0xf};
      if (t.control & ctl::toggle_cycle)
        e.ccs = !e.ccs;
    } else {
      e.deq += 16;
    }
  }
  e.deq += 16;
  e.off = 0;
  e.started = false;
}

inline void sim_xhci::check_trb(const trb& t) {
  const std::uint32_t len = t.status & 0x1ffff;
  if (len > 0 && (t.parameter & 0xffff) + len > 0x10000)
    violation("a TRB buffer across a 64 KiB line");
}

inline void sim_xhci::halt(unsigned id, unsigned d, std::uint64_t at, std::uint8_t code) {
  endpoint& e = slots_[id - 1].ep[d];
  transfer_event(id, d, at, code, d == 1 ? 0 : (load_trb(at).status & 0x1ffff) - e.off);
  e.halt_code = code;
  e.state = ep_ctx::halted;
  e.kicked = false;
  write_endpoint(id, d);
}

inline function*
sim_xhci::reached(unsigned id) { // the device on the slot's path, if at the slot's address
  const slot_state& s = slots_[id - 1];
  function* on = find(s.root_port, s.route);
  return on && on->address == (s.state == slot_ctx::default_ ? 0u : id) ? on : nullptr;
}

inline bool sim_xhci::run_endpoint(unsigned id, unsigned d) {
  endpoint& e = slots_[id - 1].ep[d];
  trb t;
  if (!current(e, t)) {
    e.kicked = false;
    return false;
  }
  if (d == 1)
    return run_control(id, e);
  return run_packet(id, d, e, t);
}

inline bool sim_xhci::run_control(unsigned id, endpoint& e) {
  const auto td = gather(e, true);
  if (td.empty() || ctl::type_of(td.back().t.control) != trb_type::status) {
    e.kicked = false; // the TD is not all there yet
    return false;
  }
  const trb& st = td.front().t;
  if (ctl::type_of(st.control) != trb_type::setup || !(st.control & ctl::idt) ||
      (st.status & 0x1ffff) != 8) {
    violation("a control TD that does not start with an immediate 8-byte Setup TRB");
    halt(id, 1, td.front().at, cc::trb);
    return true;
  }
  std::array<std::byte, 8> raw;
  std::memcpy(raw.data(), &st.parameter, 8);
  const auto s = usb::setup_packet::decode(raw);
  const std::uint32_t trt = st.control & (3u << 16);
  if (trt != (s.length == 0 ? ctl::trt_none : s.in() ? ctl::trt_in : ctl::trt_out))
    violation("Setup TRB's Transfer Type disagrees with the request");
  std::vector<td_trb> data(td.begin() + 1, td.end() - 1);
  const trb& status = td.back().t;
  const bool status_in = (status.control & ctl::dir_in) != 0;
  if (status_in != (s.length == 0 || !s.in()))
    violation("status stage in the wrong direction");
  std::uint32_t room = 0;
  for (std::size_t i = 0; i < data.size(); ++i) {
    const std::uint8_t ty = ctl::type_of(data[i].t.control);
    if (i == 0 && (ty != trb_type::data || ((data[i].t.control & ctl::dir_in) != 0) != s.in()))
      violation("Data Stage TRB missing or in the wrong direction");
    if (i > 0 && ty != trb_type::normal)
      violation("a data stage continued by something other than Normal TRBs");
    check_trb(data[i].t);
    room += data[i].t.status & 0x1ffff;
  }
  if (room != s.length)
    violation("data stage TRBs do not add up to wLength");
  if (s.request_type == 0 && s.request == usb::request::set_address)
    violation("SET_ADDRESS sent through the transfer ring");
  function* f = reached(id);
  if (f == nullptr) {
    halt(id, 1, td.front().at, cc::transaction);
    return true;
  }
  bytes out, in;
  if (!s.in())
    for (const auto& x : data) {
      auto b = load_bytes(x.t.parameter, x.t.status & 0x1ffff);
      out.insert(out.end(), b.begin(), b.end());
    }
  const reply r = f->control(s, out, in);
  if (r == reply::nak)
    return false;
  if (r != reply::ack) {
    halt(id, 1, data.empty() ? td.back().at : data.front().at,
         r == reply::stall ? cc::stall : cc::transaction);
    return true;
  }
  if (s.in()) {
    if (babble_next_control) {
      babble_next_control = false;
      halt(id, 1, data.empty() ? td.back().at : data.back().at, cc::babble);
      return true;
    }
    std::size_t n = std::min<std::size_t>(in.size(), s.length), at = 0;
    bool shorted = false;
    for (const auto& x : data) {
      const std::uint32_t len = x.t.status & 0x1ffff;
      const std::size_t k = std::min<std::size_t>(len, n - at);
      store_bytes(x.t.parameter, std::span(in).subspan(at, k));
      at += k;
      if (k < len) {
        if (x.t.control & ctl::isp)
          transfer_event(id, 1, x.at, cc::short_packet, static_cast<std::uint32_t>(len - k));
        else
          violation("a short data stage without ISP");
        shorted = true;
        break;
      }
    }
    (void)shorted;
  }
  f->after_status();
  snoop_toggles(f, s);
  if (status.control & ctl::ioc)
    transfer_event(id, 1, td.back().at, cc::success, 0);
  else
    violation("a status stage without IOC");
  skip_past(e, td);
  return true;
}

inline void sim_xhci::snoop_toggles(function* f, const usb::setup_packet& s) {
  if (s.request_type == usb::request_type::to_device &&
      s.request == usb::request::set_configuration) {
    for (auto& [k, v] : dev_toggle_)
      if (k.first == f)
        v = false;
  } else if (s.request_type == usb::request_type::to_interface &&
             s.request == usb::request::set_interface) {
    for (unsigned d : interface_endpoints(f, static_cast<std::uint8_t>(s.index)))
      device_toggle(f, d) = false;
  } else if (s.request_type == usb::request_type::to_endpoint &&
             s.request == usb::request::clear_feature && s.value == usb::feature_endpoint_halt) {
    const unsigned a = s.index & 0xff;
    device_toggle(f, 2 * (a & 0xf) + ((a & 0x80) ? 1 : 0)) = false;
  }
}

inline std::vector<unsigned> sim_xhci::interface_endpoints(function* f, std::uint8_t iface) {
  std::vector<unsigned> out;
  const auto it = std_.find(f);
  if (it == std_.end())
    return out;
  auto* sf = it->second;
  for (const auto& c : sf->configurations) {
    if (c.size() < 6 || std::to_integer<std::uint8_t>(c[5]) != sf->configuration)
      continue;
    usb::descriptor_walker w(c);
    std::uint8_t cur = 0xff;
    while (auto v = w.next()) {
      if (auto i = usb::parse_interface(*v))
        cur = i->number;
      else if (v->type == usb::descriptor::endpoint && cur == iface) {
        const unsigned a = std::to_integer<unsigned>(v->bytes[2]);
        out.push_back(2 * (a & 0xf) + ((a & 0x80) ? 1 : 0));
      }
    }
  }
  return out;
}

inline bool sim_xhci::run_packet(unsigned id, unsigned d, endpoint& e, const trb& t) {
  const bool in = (d & 1) != 0;
  const unsigned epnum = d / 2;
  if (ctl::type_of(t.control) != trb_type::normal) {
    violation("a bulk or interrupt TRB that is not a Normal TRB");
    halt(id, d, e.deq, cc::trb);
    return true;
  }
  const auto td = gather(e, false);
  if (td.empty())
    return false;
  for (const auto& x : td)
    check_trb(x.t);
  function* f = reached(id);
  if (f == nullptr) {
    halt(id, d, e.deq, cc::transaction);
    return true;
  }
  if (error_next_packet > 0) {
    --error_next_packet;
    halt(id, d, e.deq, cc::transaction);
    return true;
  }
  e.started = true;
  // Bytes left in this TD from the current position.
  std::uint32_t left = (t.status & 0x1ffff) - e.off;
  for (std::size_t i = 1; i < td.size(); ++i)
    left += td[i].t.status & 0x1ffff;
  bool& dev = device_toggle(f, d);
  if (in) {
    bytes pkt;
    const reply r = f->in(static_cast<std::uint8_t>(epnum), e.mps, pkt);
    if (r == reply::nak)
      return false;
    if (r != reply::ack) {
      halt(id, d, e.deq, r == reply::stall ? cc::stall : cc::transaction);
      return true;
    }
    if (pkt.size() > e.mps || pkt.size() > left) {
      halt(id, d, e.deq, cc::babble);
      return true;
    }
    if (dev != e.host_toggle) { // a packet the host takes for a repeat: lost
      ++toggle_mismatches;
      dev = !dev;
      return true;
    }
    dev = !dev;
    e.host_toggle = !e.host_toggle;
    // Write the packet across the TD's TRBs from the current position.
    std::size_t put = 0;
    while (put < pkt.size()) {
      trb cur;
      current(e, cur);
      const std::uint32_t len = cur.status & 0x1ffff;
      const std::size_t k = std::min<std::size_t>(len - e.off, pkt.size() - put);
      store_bytes(cur.parameter + e.off, std::span(pkt).subspan(put, k));
      put += k;
      e.off += static_cast<std::uint32_t>(k);
      if (e.off == len && (cur.control & ctl::chain) && put < pkt.size()) {
        e.deq += 16;
        e.off = 0;
      }
    }
    trb cur;
    current(e, cur);
    const std::uint32_t len = cur.status & 0x1ffff;
    const bool short_pkt = pkt.size() < e.mps;
    const bool trb_full = e.off == len;
    if (short_pkt) {
      if (cur.control & ctl::isp)
        transfer_event(id, d, e.deq, cc::short_packet, len - e.off);
      else if (cur.control & ctl::ioc)
        transfer_event(id, d, e.deq, cc::short_packet, len - e.off);
      const bool mid = e.deq != td.back().at;
      skip_past(e, td);
      if (trailing_success && mid)
        transfer_event(id, d, td.back().at, cc::success, 0);
      return true;
    }
    if (trb_full)
      advance_full(id, d, e, cur, td);
    return true;
  }
  // OUT: the next packet from the current position.
  bytes pkt;
  {
    std::uint64_t at = e.deq;
    std::uint32_t off = e.off;
    std::size_t want = std::min<std::uint32_t>(e.mps, left);
    std::size_t i = 0;
    while (i < td.size() && td[i].at != at)
      ++i;
    while (pkt.size() < want && i < td.size()) {
      const std::uint32_t len = td[i].t.status & 0x1ffff;
      const std::size_t k = std::min<std::size_t>(len - off, want - pkt.size());
      auto b = load_bytes(td[i].t.parameter + off, k);
      pkt.insert(pkt.end(), b.begin(), b.end());
      off = 0;
      ++i;
    }
  }
  const reply r = f->out(static_cast<std::uint8_t>(epnum), pkt);
  if (r == reply::nak)
    return false;
  if (r != reply::ack) {
    halt(id, d, e.deq, r == reply::stall ? cc::stall : cc::transaction);
    return true;
  }
  if (dev != e.host_toggle) {
    // The device takes it for a repeat (and drops it); the host goes on.
    ++toggle_mismatches;
    e.host_toggle = !e.host_toggle;
  } else {
    dev = !dev;
    e.host_toggle = !e.host_toggle;
  }
  std::size_t moved = pkt.size();
  for (;;) {
    trb cur;
    current(e, cur);
    const std::uint32_t len = cur.status & 0x1ffff;
    const std::size_t k = std::min<std::size_t>(len - e.off, moved);
    e.off += static_cast<std::uint32_t>(k);
    moved -= k;
    if (e.off == len) {
      if (e.deq == td.back().at) {
        advance_full(id, d, e, cur, td);
        return true;
      }
      e.deq += 16;
      e.off = 0;
      // through a link inside the TD
      trb nx;
      current(e, nx);
      if (moved == 0)
        return true;
    } else {
      return true;
    }
  }
}

inline void sim_xhci::advance_full(unsigned id, unsigned d, endpoint& e, const trb& cur,
                                   const std::vector<td_trb>& td) {
  if (e.deq == td.back().at) {
    if (cur.control & ctl::ioc)
      transfer_event(id, d, e.deq, cc::success, 0);
    skip_past(e, td);
  } else {
    e.deq += 16;
    e.off = 0;
  }
}

} // namespace vtr::xhci::testing
