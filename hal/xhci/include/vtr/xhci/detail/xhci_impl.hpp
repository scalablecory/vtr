// The bodies of xhci::host's member functions for bring-up, the ports, rings, slots,
// commands and TDs (vtr/xhci/xhci.hpp, which declares them with their contracts; the
// event handling is in xhci_events.hpp). Part of xhci.hpp, which includes it at its end;
// included first, it includes xhci.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/xhci/xhci.hpp> // IWYU pragma: keep

namespace vtr::xhci {

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
template <class WasReset>
std::expected<void, init_error> host<B, Dma, A>::init(B bus, std::uint64_t bus_bytes, Dma& dma,
                                                      time::clock_ref clock,
                                                      WasReset was_reset) noexcept {
  shutdown();
  if (wedged_)
    return std::unexpected(init_error::halt_timeout);
  if (bus_bytes < cap::bytes)
    return std::unexpected(init_error::no_device);
  r_ = regs::block<B>(bus);
  dma_ = &dma;
  clock_ = clock;
  const std::uint32_t c0 = rd(cap::caplength);
  op_ = c0 & 0xff;
  const std::uint32_t version = c0 >> 16;
  const std::uint32_t hcs1 = rd(cap::hcsparams1), hcs2 = rd(cap::hcsparams2);
  hcc_ = rd(cap::hccparams1);
  db_ = rd(cap::dboff) & ~3u;
  rt_ = rd(cap::rtsoff) & ~31u;
  if (c0 == 0xffffffffu || op_ < 0x20 || version < 0x0090 || version > 0x01ff ||
      bits::max_slots(hcs1) == 0 || bits::max_intrs(hcs1) == 0 || db_ < op_ || rt_ < op_)
    return std::unexpected(init_error::no_device);
  slots_en_ = std::min<unsigned>(bits::max_slots(hcs1), usb::max_address);
  ports_ = bits::max_ports(hcs1);
  // The controller says where its register sets are: each one used must lie inside the
  // window, and CAPLENGTH must keep the dwords aligned (the other offsets are by layout).
  if ((op_ & 3) != 0 ||
      std::uint64_t{op_} + op::ports + std::uint64_t{ports_} * op::port_stride > bus_bytes ||
      std::uint64_t{rt_} + rt::interrupter + rt::stride > bus_bytes ||
      std::uint64_t{db_} + 4 * (std::uint64_t{slots_en_} + 1) > bus_bytes)
    return std::unexpected(init_error::no_device);
  scratchpads_ = bits::scratchpads(hcs2);
  stride_ = (hcc_ & bits::hcc_csz) ? 64 : 32;
  read_extended_capabilities(bus_bytes);

  if (!wait([&] { return !(rd(op_ + op::usbsts) & bits::sts_cnr); }, reset_limit))
    return std::unexpected(init_error::reset_timeout);
  if (!(rd(op_ + op::usbsts) & bits::sts_hch)) {
    wr(op_ + op::usbcmd, rd(op_ + op::usbcmd) & ~bits::cmd_run);
    if (!wait([&] { return (rd(op_ + op::usbsts) & bits::sts_hch) != 0; }, reset_limit))
      return std::unexpected(init_error::halt_timeout);
  }
  wr(op_ + op::usbcmd, bits::cmd_hcrst);
  if (!wait(
          [&] {
            return !(rd(op_ + op::usbcmd) & bits::cmd_hcrst) &&
                   !(rd(op_ + op::usbsts) & bits::sts_cnr);
          },
          reset_limit))
    return std::unexpected(init_error::reset_timeout);
  if (!(rd(op_ + op::pagesize) & 1))
    return std::unexpected(init_error::unsupported);
  was_reset();

  const run shared = take_run(memory_bytes(), memory_bytes());
  if (shared.start == nullptr)
    return std::unexpected(init_error::no_memory);
  mem_ = new (shared.start) memory;
  base_ = shared.at;
  if (scratchpads_ > 0) {
    const run pads = take_run(scratchpad_bytes(), scratchpad_bytes());
    if (pads.start == nullptr) {
      give_memory();
      return std::unexpected(init_error::no_memory);
    }
    pads_ = pads.start;
    auto* const list = reinterpret_cast<std::uint64_t*>(shared.start + sizeof(memory));
    for (unsigned i = 0; i < scratchpads_; ++i)
      list[i] = pads.at + std::uint64_t{i} * page_bytes;
    mem_->dcbaa[0] = bus_of(list);
  }

  wr(op_ + op::config, slots_en_);
  wr64(op_ + op::dcbaap, bus_of(mem_->dcbaa));
  trb& link = mem_->commands[command_trbs - 1];
  link.parameter = bus_of(mem_->commands);
  link.control = ctl::type(trb_type::link) | ctl::toggle_cycle;
  cmd_enq_ = 0;
  cmd_cycle_ = true;
  wr64(op_ + op::crcr, bus_of(mem_->commands) | bits::crcr_rcs);
  mem_->erst[0] = {bus_of(mem_->events), event_trbs, 0};
  ev_deq_ = 0;
  ev_cycle_ = true;
  const std::uint32_t ir = rt_ + rt::interrupter;
  wr(ir + rt::erstsz, 1);
  wr64(ir + rt::erdp, bus_of(mem_->events));
  wr64(ir + rt::erstba, bus_of(mem_->erst));
  wr(ir + rt::imod, interrupt_moderation);
  wr(ir + rt::iman, bits::iman_ie | bits::iman_ip);
  addr_.fill(0);
  pending_ = attach{};
  zero_port_ = 0;
  cmd_ = command{};
  barrier::dma_wmb(); // the rings and tables before the controller runs
  wr(op_ + op::usbcmd, bits::cmd_run | bits::cmd_inte | bits::cmd_hsee);
  if (!wait([&] { return !(rd(op_ + op::usbsts) & bits::sts_hch); }, reset_limit)) {
    wr(op_ + op::usbcmd, 0);
    await_halt(); // it may have started since
    give_memory();
    return std::unexpected(init_error::halt_timeout);
  }
  if (hcc_ & bits::hcc_ppc)
    for (unsigned p = 1; p <= ports_; ++p)
      wr(portsc(p), (rd(portsc(p)) & bits::portsc_preserve) | bits::portsc_pp);
  ready_ = true;
  return {};
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
unsigned host<B, Dma, A>::running() const noexcept {
  unsigned n = 0;
  for (const slot* s : slots_)
    if (s != nullptr)
      n += static_cast<unsigned>(std::popcount(s->active));
  return n;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
usb::port_status host<B, Dma, A>::port(unsigned n) noexcept {
  if (!ready_ || n == 0 || n > ports_)
    return {};
  const std::uint32_t v = rd(portsc(n));
  usb::port_status s;
  s.connected = (v & bits::portsc_ccs) != 0;
  s.enabled = (v & bits::portsc_ped) != 0 && !(v & bits::portsc_pr);
  s.overcurrent = (v & bits::portsc_oca) != 0;
  s.speed = speed_of(n, bits::port_speed(v));
  return s;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::set_port_reset(unsigned n, bool on) noexcept {
  if (!ready_ || n == 0 || n > ports_ || !on)
    return;
  doom([&](const slot& s) { return s.where.root_port == n; });
  free_address_zero(static_cast<std::uint8_t>(n));
  wr(portsc(n), (rd(portsc(n)) & bits::portsc_preserve) | bits::portsc_pr);
  pending_ = attach{true, path{static_cast<std::uint8_t>(n), 0, 0, -1, 0, 0, 0}};
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::poll() noexcept {
  if (!ready_) {
    const bool freed = wedged_ && leave_quarantine();
    q_.fail_pending(io::error::closed);
    return q_.deliver() || freed;
  }
  bool progress = false;
  const std::uint32_t ir = rt_ + rt::interrupter;
  if (const std::uint32_t iman = rd(ir + rt::iman); iman & bits::iman_ip)
    wr(ir + rt::iman, bits::iman_ie | bits::iman_ip);
  const std::uint32_t sts = rd(op_ + op::usbsts);
  if (sts & bits::sts_w1c)
    wr(op_ + op::usbsts, sts & bits::sts_w1c);
  if (sts & (bits::sts_hse | bits::sts_hce)) {
    ++stats_.host_errors;
    fail_controller();
    q_.deliver();
    return true;
  }
  progress |= read_events();
  if (!ready_) { // an event stopped the controller: it gets no more work
    q_.deliver();
    return true;
  }
  while (usb::transfer* t = q_.next()) {
    progress = true;
    t->untouched = true; // until queue_td() puts it on a ring
    bind(*t);
  }
  progress |= service();
  if (cmd_.active && clock_.now() - cmd_.issued > command_limit) {
    ++stats_.command_timeouts;
    fail_controller();
    q_.deliver();
    return true;
  }
  progress |= q_.reap_canceled();
  progress |= q_.deliver();
  return progress;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::shutdown() noexcept {
  if (!ready_) {
    if (wedged_)
      (void)leave_quarantine();
    return; // nothing else is held: every other way out of ready_ gave it back
  }
  wr(rt_ + rt::interrupter + rt::iman, bits::iman_ip);
  halt_and_release();
  q_.deliver();
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
template <class F>
bool host<B, Dma, A>::wait(F done, time::duration limit) noexcept {
  const time::instant end = clock_.now() + limit;
  for (std::uint32_t i = 0; i < wait_polls; ++i) {
    if (done())
      return true;
    if (clock_.now() >= end)
      return done();
  }
  return done();
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::read_extended_capabilities(std::uint64_t bus_bytes) noexcept {
  for (auto& p : port_info_)
    p = port_protocol{};
  psi_used_ = 0;
  std::uint32_t at = bits::xecp(hcc_);
  // An entry past the window ends the list; one the window cuts short is passed over. (64
  // steps of at most 1020 bytes from at most 256 KiB: `at` cannot wrap.)
  for (unsigned guard = 0; at != 0 && guard < 64 && at + 4 <= bus_bytes; ++guard) {
    const std::uint32_t head = rd(at);
    const std::uint8_t id = head & 0xff;
    if (id == ext::legacy && at + ext::legacy_bytes <= bus_bytes)
      take_ownership(at);
    else if (id == ext::protocol && at + ext::protocol_bytes <= bus_bytes)
      read_protocol(at, head, bus_bytes);
    const std::uint32_t next = ((head >> 8) & 0xff) * 4;
    at = next == 0 ? 0 : at + next;
  }
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::take_ownership(std::uint32_t at) noexcept {
  const std::uint32_t v = rd(at);
  if (!(v & ext::bios_owned)) {
    wr(at, v | ext::os_owned);
  } else {
    wr(at, v | ext::os_owned);
    if (!wait([&] { return !(rd(at) & ext::bios_owned); }, reset_limit)) {
      ++stats_.handoff_timeouts; // as Linux does: take it anyway
      wr(at, (rd(at) & ~ext::bios_owned) | ext::os_owned);
    }
  }
  const std::uint32_t ctl = rd(at + 4);
  wr(at + 4, (ctl & ~ext::legctl_smi_enables) | ext::legctl_smi_status);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::read_protocol(std::uint32_t at, std::uint32_t head,
                                    std::uint64_t bus_bytes) noexcept {
  const std::uint8_t major = static_cast<std::uint8_t>(head >> 24);
  const std::uint32_t d2 = rd(at + 8);
  const unsigned first = d2 & 0xff, count = (d2 >> 8) & 0xff, psic = d2 >> 28;
  const std::uint8_t slot_type = rd(at + 12) & 0x1f;
  const std::uint8_t psi_first = static_cast<std::uint8_t>(psi_used_);
  for (unsigned i = 0; i < psic && psi_used_ < psi_.size(); ++i) {
    const std::uint32_t entry = at + ext::protocol_bytes + 4 * i;
    if (entry + 4 > bus_bytes)
      break;
    psi_[psi_used_++] = parse_psi(rd(entry));
  }
  for (unsigned p = first; p < first + count && p <= port_info_.size(); ++p)
    if (p >= 1)
      port_info_[p - 1] = {major, slot_type, psi_first,
                           static_cast<std::uint8_t>(psi_used_ - psi_first)};
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
usb::speed host<B, Dma, A>::speed_of(unsigned n, unsigned psiv) const noexcept {
  const port_protocol& p = port_info_[n - 1];
  for (unsigned i = 0; i < p.psi_count; ++i)
    if (psi_[p.psi_first + i].value == psiv)
      return speed_of_rate(psi_[p.psi_first + i].bits_per_second);
  return default_speed(p.major, psiv);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::begin_input(slot& s, std::uint32_t drop, std::uint32_t add) noexcept {
  std::memset(mem_->input, 0, sizeof(mem_->input));
  std::uint32_t* control = ctx(mem_->input, 0);
  control[0] = drop;
  control[1] = add;
  unsigned entries = 1;
  for (unsigned d = 2; d < 32; ++d)
    if ((s.ep[d].configured && !(drop & (1u << d))) || (add & (1u << d)))
      entries = d;
  std::uint32_t* sc = ctx(mem_->input, 1);
  sc[0] = slot_ctx::dw0(s.where.route, s.psiv, s.mtt, s.hub, entries);
  sc[1] = slot_ctx::dw1(s.where.root_port, s.hub ? s.hub_ports : 0);
  const bool tt = s.speed == usb::speed::low || s.speed == usb::speed::full;
  sc[2] = slot_ctx::dw2(tt ? s.where.tt_slot : 0, tt ? s.where.tt_port : 0, s.ttt);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::input_endpoint(unsigned dci, const endpoint& e,
                                     std::uint64_t dequeue) noexcept {
  std::uint32_t* c = ctx(mem_->input, 1 + dci);
  const bool interrupt = e.type == ep_ctx::interrupt_in || e.type == ep_ctx::interrupt_out;
  c[0] = ep_ctx::dw0(e.interval);
  c[1] = ep_ctx::dw1(e.type, e.mps);
  c[2] = static_cast<std::uint32_t>(dequeue);
  c[3] = static_cast<std::uint32_t>(dequeue >> 32);
  const std::uint16_t average = e.type == ep_ctx::control ? 8 : interrupt ? 1024 : 3072;
  c[4] = ep_ctx::dw4(average, interrupt ? e.mps : 0);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
auto host<B, Dma, A>::take_run(std::size_t bytes, std::size_t shared) noexcept -> run {
  void* const start = pages_.allocate(bytes, page_bytes);
  if (start == nullptr)
    return {};
  std::memset(start, 0, bytes);
  const auto span = std::span<const std::byte>(static_cast<const std::byte*>(start), shared);
  const auto at = dma_->map_static(span);
  if (at && ((hcc_ & bits::hcc_ac64) || at->value + shared <= 0x1'0000'0000ull))
    return {static_cast<std::byte*>(start), at->value};
  if (at) // where the controller cannot reach
    dma_->unmap_static(span);
  pages_.deallocate(start, bytes, page_bytes);
  return {};
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::give_run(void* start, std::size_t bytes, std::size_t shared) noexcept {
  dma_->unmap_static(std::span<const std::byte>(static_cast<const std::byte*>(start), shared));
  pages_.deallocate(start, bytes, page_bytes);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
auto host<B, Dma, A>::take_slot(unsigned index) noexcept -> slot* {
  const run r = take_run(sizeof(device_memory) + sizeof(slot), sizeof(device_memory));
  if (r.start == nullptr)
    return nullptr;
  auto* const s = new (r.start + sizeof(device_memory)) slot;
  s->memory = new (r.start) device_memory;
  s->at = r.at;
  s->index = static_cast<std::int8_t>(index);
  slots_[index] = s;
  return s;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::give_slot(slot& s) noexcept {
  for (const ring_page& p : s.more)
    if (p.rings != nullptr)
      give_run(p.rings, page_bytes, page_bytes);
  device_memory* const start = s.memory;
  slots_[s.index] = nullptr;
  s.~slot();
  give_run(start, sizeof(device_memory) + sizeof(slot), sizeof(device_memory));
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::take_ring(slot& s, endpoint& e) noexcept {
  if (e.ring != nullptr)
    return true;
  if (s.rings_free == 0) {
    unsigned n = 0; // (`more` has room for a ring per endpoint: one entry is empty)
    while (s.more[n].rings != nullptr)
      ++n;
    const run r = take_run(page_bytes, page_bytes);
    if (r.start == nullptr) {
      ++stats_.no_ring;
      return false;
    }
    s.more[n] = {reinterpret_cast<ring*>(r.start), r.at};
    s.rings_free = std::uint64_t{(1u << page_rings) - 1} << (first_rings + n * page_rings);
  }
  const auto number = static_cast<unsigned>(std::countr_zero(s.rings_free));
  s.rings_free &= s.rings_free - 1;
  e.ring_number = static_cast<std::uint8_t>(number);
  if (number < first_rings) {
    e.ring = s.memory->rings[number];
    e.ring_bus = s.at + offsetof(device_memory, rings) + number * sizeof(ring);
  } else {
    const ring_page& p = s.more[(number - first_rings) / page_rings];
    const unsigned in_page = (number - first_rings) % page_rings;
    e.ring = p.rings[in_page];
    e.ring_bus = p.at + in_page * sizeof(ring);
  }
  reset_ring(e);
  return true;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::reset_ring(endpoint& e) noexcept {
  std::memset(static_cast<void*>(e.ring), 0, sizeof(ring));
  e.ring[ring_trbs - 1].parameter = e.ring_bus;
  e.ring[ring_trbs - 1].control = ctl::type(trb_type::link) | ctl::toggle_cycle;
  e.enq = 0;
  e.cycle = true;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::free_ring(slot& s, endpoint& e) noexcept {
  if (e.ring != nullptr)
    s.rings_free |= std::uint64_t{1} << e.ring_number;
  e.ring = nullptr;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
unsigned host<B, Dma, A>::push(endpoint& e, trb t, bool first) noexcept {
  trb* r = e.ring;
  const unsigned at = e.enq;
  const bool c = first ? !e.cycle : e.cycle;
  t.control = (t.control & ~ctl::cycle) | (c ? ctl::cycle : 0);
  r[at] = t;
  if (++e.enq == ring_trbs - 1) {
    trb& link = r[ring_trbs - 1];
    link.control = ctl::type(trb_type::link) | ctl::toggle_cycle | (t.control & ctl::chain) |
                   (e.cycle ? ctl::cycle : 0);
    e.enq = 0;
    e.cycle = !e.cycle;
  }
  return at;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::issue(trb t, std::uint8_t kind, int slot_index, unsigned dci,
                            std::uint8_t variant) noexcept {
  trb& at = mem_->commands[cmd_enq_];
  at.parameter = t.parameter;
  at.status = t.status;
  barrier::dma_wmb(); // the TRB's other words before its cycle bit
  at.control = (t.control & ~ctl::cycle) | (cmd_cycle_ ? ctl::cycle : 0);
  cmd_ = command{true,
                 kind,
                 static_cast<std::int8_t>(slot_index),
                 static_cast<std::uint8_t>(dci),
                 variant,
                 0,
                 bus_of(&at),
                 clock_.now()};
  if (++cmd_enq_ == command_trbs - 1) {
    trb& link = mem_->commands[command_trbs - 1];
    link.control = ctl::type(trb_type::link) | ctl::toggle_cycle | (cmd_cycle_ ? ctl::cycle : 0);
    cmd_enq_ = 0;
    cmd_cycle_ = !cmd_cycle_;
  }
  if (slot_index >= 0 && dci != 0)
    slots_[slot_index]->ep[dci].cmd_busy = true;
  ++stats_.commands;
  barrier::dma_wmb(); // the command (and its input context) before the doorbell
  wr(db_, 0);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::bind(usb::transfer& t) noexcept {
  const usb::pipe& p = *t.p;
  const bool control = p.type == usb::transfer_type::control;
  if (p.max_packet == 0 || p.max_packet > (control ? 512 : 1024) || p.endpoint > 15 ||
      p.address > usb::max_address || p.type == usb::transfer_type::isochronous) {
    fail(t, io::error::invalid_argument);
    return;
  }
  int si = -1;
  if (p.address == 0) {
    si = default_slot();
    if (si < 0 && pending_.valid) {
      si = new_slot(pending_.where, p.speed);
      if (si < 0) {
        fail(t, io::error::no_buffer_space);
        return;
      }
      pending_.valid = false;
    }
  } else if (addr_[p.address] != 0 && !slots_[addr_[p.address] - 1]->doomed) {
    si = addr_[p.address] - 1;
  }
  if (si < 0) {
    fail(t, io::error::not_connected);
    return;
  }
  slot& s = *slots_[si];
  if (is_set_address(t) && (p.address != 0 || t.setup.value == 0 ||
                            t.setup.value > usb::max_address || t.setup.length != 0)) {
    fail(t, io::error::invalid_argument);
    return;
  }
  const unsigned dci = dci_of(p.endpoint, p.dir, p.type);
  endpoint& e = s.ep[dci];
  if (e.current != nullptr) {
    e.waiting.push_back(t);
    return;
  }
  activate(s, dci, t);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::activate(slot& s, unsigned dci, usb::transfer& t) noexcept {
  endpoint& e = s.ep[dci];
  e.current = &t;
  e.queued = e.done = e.mapped = e.short_seen = false;
  e.need_stop = e.need_reset = e.need_dequeue = e.need_hub = e.need_deconfigure = false;
  e.need_address = is_set_address(t);
  e.stop_again = e.stop_waits = false;
  e.moved = 0;
  e.result = std::size_t{0};
  s.active |= 1u << dci;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
int host<B, Dma, A>::default_slot() noexcept {
  for (const slot* s : slots_)
    if (s != nullptr && !s->doomed && s->st != slot_state::addressed && s->address == 0)
      return s->index;
  return -1;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
int host<B, Dma, A>::new_slot(const path& where, usb::speed spd) noexcept {
  // One record for each slot the controller has; a device that left keeps its own until the
  // controller has disabled the slot.
  unsigned index = 0;
  while (index < slots_en_ && slots_[index] != nullptr)
    ++index;
  slot* const s = index < slots_en_ ? take_slot(index) : nullptr;
  if (s == nullptr) {
    ++stats_.no_slot;
    return -1;
  }
  s->st = slot_state::wanted;
  s->where = where;
  s->speed = spd;
  s->psiv = default_psiv(spd);
  if (where.route == 0 && where.root_port != 0) {
    const std::uint32_t v = rd(portsc(where.root_port));
    if (bits::port_speed(v) != 0)
      s->psiv = bits::port_speed(v);
  }
  return static_cast<int>(index);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
template <class F>
void host<B, Dma, A>::doom(F which, io::error why) noexcept {
  bool more = true;
  while (more) { // a hub's children go with it
    more = false;
    for (slot* s : slots_) {
      if (s == nullptr || s->doomed)
        continue;
      const bool child = s->where.parent >= 0 && slots_[s->where.parent]->doomed;
      if (child || which(*s)) {
        s->doomed = true;
        s->doom_error = why;
        ++stats_.port_losses;
        if (s->address != 0 && addr_[s->address] == s->index + 1)
          addr_[s->address] = 0;
        if (pending_.where.parent == s->index)
          pending_ = attach{}; // the device expected behind this hub cannot be reached
        more = true;
      }
    }
  }
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::release(slot& s) noexcept {
  for (unsigned d = 1; d < 32; ++d) {
    endpoint& e = s.ep[d];
    if (e.current != nullptr) {
      e.done = true;
      e.result = std::unexpected(s.doom_error);
      e.need_stop = e.need_reset = e.need_dequeue = e.need_hub = e.need_deconfigure = false;
      e.need_address = false;
      e.cmd_busy = false;
      complete(s, d, false);
    }
    while (usb::transfer* w = e.waiting.pop_front())
      fail(*w, s.doom_error);
  }
  if (s.address != 0 && addr_[s.address] == s.index + 1)
    addr_[s.address] = 0;
  for (slot* c : slots_) // children lose their parent record
    if (c != nullptr && c->where.parent == s.index)
      c->where.parent = -1;
  if (wedged_)
    return; // the controller may still use its context and rings: leave_quarantine() gives them
  if (s.id != 0)
    mem_->dcbaa[s.id] = 0;
  give_slot(s);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::complete(slot& s, unsigned dci, bool next) noexcept {
  endpoint& e = s.ep[dci];
  usb::transfer* t = e.current;
  if (e.mapped) {
    const auto dir =
        e.in ? machine::dma_read_direction(t->buffer) : machine::dma_direction::to_device;
    if (wedged_) { // the controller may still use it: kept, mapped
      e.kept = std::move(t->buffer);
      e.kept_dir = dir;
    } else {
      dma_->unmap(t->buffer, dir);
    }
  }
  e.mapped = false;
  e.current = nullptr;
  e.queued = false;
  s.active &= ~(1u << dci);
  q_.finish(*t, std::move(e.result));
  if (next)
    if (usb::transfer* w = e.waiting.pop_front())
      activate(s, dci, *w);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::service() noexcept {
  bool progress = false;
  for (unsigned i = 0; i < slots_en_; ++i) {
    if (slots_[i] == nullptr)
      continue;
    slot& s = *slots_[i];
    if (s.doomed) {
      if (!s.disabling && (s.st == slot_state::wanted || s.id == 0) &&
          !(cmd_.active && cmd_.slot == static_cast<int>(i))) {
        release(s); // never enabled on the controller
        progress = true;
      }
      continue;
    }
    for (unsigned d = 1; d < 32; ++d) {
      endpoint& e = s.ep[d];
      e.waiting.for_each([&](usb::transfer& w) {
        if (w.cancel_requested) {
          intrusive_list<usb::transfer>::erase(w);
          q_.finish(w, std::unexpected(io::error::canceled));
          progress = true;
        }
      });
      if (e.current == nullptr)
        continue;
      if (e.current->cancel_requested && !e.done) {
        if (!e.queued && !e.cmd_busy) {
          e.done = true;
          e.result = std::unexpected(io::error::canceled);
          e.need_address = e.need_hub = e.need_deconfigure = false;
        } else if (e.queued && !e.need_stop && !e.cmd_busy) {
          e.need_stop = true;
          ++stats_.cancels;
        }
      }
      if (!e.done && !e.queued && !e.cmd_busy && !e.need_address && ready_to_queue(s, d)) {
        queue_td(s, d);
        progress = true;
      }
      if (e.done && !e.cmd_busy && !e.need_stop && !e.need_reset && !e.need_dequeue &&
          !e.need_hub && !e.need_deconfigure) {
        complete(s, d);
        progress = true;
      }
    }
  }
  release_stops();
  if (!cmd_.active)
    progress |= next_command();
  return progress;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::ready_to_queue(slot& s, unsigned dci) noexcept {
  const endpoint& e = s.ep[dci];
  const usb::pipe& p = *e.current->p;
  if (dci == 1) {
    if (s.st != slot_state::default_ && s.st != slot_state::addressed)
      return false;
    return (s.st != slot_state::addressed || p.max_packet == s.ep0_mps) &&
           set_aside(s, resets_toggles(s, e.current->setup));
  }
  if (s.st != slot_state::addressed || !e.configured || e.stale || e.need_dequeue ||
      !matches(s, e, p))
    return false;
  const endpoint& ep0 = s.ep[1];
  return ep0.current == nullptr || ep0.done ||
         (resets_toggles(s, ep0.current->setup) & (1u << dci)) == 0;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::next_command() noexcept {
  for (unsigned i = 0; i < slots_en_; ++i) {
    if (slots_[i] == nullptr)
      continue;
    slot& s = *slots_[i];
    if (s.doomed && s.id != 0 && !s.disabling) {
      s.disabling = true;
      issue({0, 0, ctl::type(trb_type::disable_slot) | ctl::slot(s.id)}, trb_type::disable_slot,
            static_cast<int>(i), 0, 0);
      return true;
    }
  }
  for (unsigned i = 0; i < slots_en_; ++i) {
    if (slots_[i] == nullptr || slots_[i]->doomed)
      continue;
    slot& s = *slots_[i];
    for (unsigned d = 1; d < 32; ++d)
      if ((s.active & (1u << d)) && command_for(i, s, d))
        return true;
  }
  return false;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::command_for(unsigned i, slot& s, unsigned d) noexcept {
  endpoint& e = s.ep[d];
  if (e.cmd_busy)
    return false;
  const int si = static_cast<int>(i);
  if (e.need_stop) {
    if (e.stop_waits)
      return false;
    issue({0, 0, ctl::type(trb_type::stop_endpoint) | ctl::slot(s.id) | ctl::endpoint(d)},
          trb_type::stop_endpoint, si, d, 0);
    return true;
  }
  if (e.need_reset) {
    ++stats_.resets;
    issue({0, 0,
           ctl::type(trb_type::reset_endpoint) | ctl::slot(s.id) | ctl::endpoint(d) |
               (e.reset_tsp ? ctl::tsp : 0)},
          trb_type::reset_endpoint, si, d, 0);
    return true;
  }
  if (e.need_dequeue) {
    ++stats_.dequeues;
    issue({dequeue_of(e), 0,
           ctl::type(trb_type::set_tr_dequeue) | ctl::slot(s.id) | ctl::endpoint(d)},
          trb_type::set_tr_dequeue, si, d, 0);
    return true;
  }
  if (e.need_hub) {
    begin_input(s, 0, 1);
    issue({bus_of(mem_->input), 0, ctl::type(trb_type::configure_endpoint) | ctl::slot(s.id)},
          trb_type::configure_endpoint, si, d, cfg_hub);
    return true;
  }
  if (e.need_deconfigure) {
    std::uint32_t drop = 0;
    for (unsigned x = 2; x < 32; ++x)
      if (s.ep[x].configured && s.ep[x].current == nullptr)
        drop |= 1u << x;
    if (drop == 0) {
      e.need_deconfigure = false;
      return false;
    }
    begin_input(s, drop, 1);
    issue({bus_of(mem_->input), 0, ctl::type(trb_type::configure_endpoint) | ctl::slot(s.id)},
          trb_type::configure_endpoint, si, d, cfg_drop);
    // From here on a transfer for one of them configures it again, after this command.
    cmd_.dropped = drop;
    for (unsigned x = 2; x < 32; ++x)
      if (drop & (1u << x))
        s.ep[x].configured = false;
    return true;
  }
  if (e.done || e.queued)
    return false;
  // What the transfer waits for.
  if (s.st == slot_state::wanted) {
    s.st = slot_state::enabling;
    const std::uint8_t type = port_info_[s.where.root_port - 1].slot_type;
    issue({0, 0, ctl::type(trb_type::enable_slot) | (std::uint32_t{type} << 16)},
          trb_type::enable_slot, si, 0, 0);
    return true;
  }
  if (s.st == slot_state::enabling)
    return false;
  const usb::pipe& p = *e.current->p;
  if (d == 1 && (e.need_address || s.st == slot_state::enabled)) {
    // Address Device: BSR=1 for the first transfer, BSR=0 for SET_ADDRESS.
    if (!take_ring(s, e)) {
      finish_now(s, d, io::error::no_buffer_space);
      return false;
    }
    const bool bsr = !e.need_address;
    s.ep0_mps = bsr ? default_max_packet0(s.speed, p.max_packet) : p.max_packet;
    e.type = ep_ctx::control;
    e.mps = s.ep0_mps;
    e.interval = 0;
    begin_input(s, 0, 3);
    input_endpoint(1, e, dequeue_of(e));
    issue({bus_of(mem_->input), 0,
           ctl::type(trb_type::address_device) | ctl::slot(s.id) | (bsr ? ctl::bsr : 0)},
          trb_type::address_device, si, d, bsr ? 1 : 0);
    return true;
  }
  if (d == 1 && s.st == slot_state::addressed && p.max_packet != s.ep0_mps) {
    ++stats_.evaluations;
    e.mps = p.max_packet;
    begin_input(s, 0, 2);
    input_endpoint(1, e, dequeue_of(e));
    issue({bus_of(mem_->input), 0, ctl::type(trb_type::evaluate_context) | ctl::slot(s.id)},
          trb_type::evaluate_context, si, d, 0);
    return true;
  }
  if (d >= 2 && s.st == slot_state::addressed && (!e.configured || e.stale || !matches(s, e, p))) {
    const bool drop = e.configured;
    if (drop)
      ++stats_.reconfigurations;
    if (!take_ring(s, e)) {
      finish_now(s, d, io::error::no_buffer_space);
      return false;
    }
    reset_ring(e);
    e.type = ep_ctx::type_of(p.type, p.dir);
    e.mps = p.max_packet;
    e.interval = ep_ctx::interval(p.type, s.speed, p.interval);
    begin_input(s, drop ? 1u << d : 0, 1u | (1u << d));
    input_endpoint(d, e, dequeue_of(e));
    issue({bus_of(mem_->input), 0, ctl::type(trb_type::configure_endpoint) | ctl::slot(s.id)},
          trb_type::configure_endpoint, si, d, cfg_endpoint);
    return true;
  }
  if (d >= 2 && s.st != slot_state::addressed)
    finish_now(s, d, io::error::not_connected); // no device behind this address yet
  return false;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::finish_now(slot& s, unsigned d, io::error why) noexcept {
  endpoint& e = s.ep[d];
  e.done = true;
  e.result = std::unexpected(why);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::queue_td(slot& s, unsigned d) noexcept {
  endpoint& e = s.ep[d];
  usb::transfer& t = *e.current;
  const usb::pipe& p = *t.p;
  const bool control = p.type == usb::transfer_type::control;
  bool in = control ? t.setup.in() : p.dir == usb::direction::in;
  std::uint32_t length = 0;
  if (control) {
    length = t.setup.length;
    if (t.setup.length == 0)
      in = false;
    if (in ? t.buffer.tailroom() < length : t.buffer.size() != length) {
      finish_now(s, d, io::error::invalid_argument);
      return;
    }
  } else if (in) {
    length = usb::in_request_size(p, t.buffer.empty() ? 0 : t.buffer.tailroom());
    length = std::min(length, max_transfer - max_transfer % p.max_packet);
    if (length == 0) {
      finish_now(s, d, io::error::invalid_argument);
      return;
    }
  } else {
    length = t.buffer.size();
    if (length > max_transfer) {
      finish_now(s, d, io::error::invalid_argument);
      return;
    }
  }
  t.requested = length;
  std::uint64_t addr = 0;
  e.in = in;
  if (length > 0) {
    const auto a = dma_->map(t.buffer, in ? machine::dma_read_direction(t.buffer)
                                          : machine::dma_direction::to_device);
    if (!a) {
      ++stats_.dma_map_failures;
      finish_now(s, d, io::error::no_buffer_space);
      return;
    }
    e.mapped = true;
    addr = a->value + (in ? t.buffer.size() : 0);
    if (!(hcc_ & bits::hcc_ac64) && addr + length > 0x1'0000'0000ull) {
      finish_now(s, d, io::error::invalid_argument);
      return;
    }
  }
  if (control && resets_hub_port(s, t.setup)) // now, whatever becomes of the request
    free_address_zero(0);
  ++stats_.tds;
  t.untouched = false; // (a TD set aside by a stop is queued a second time)
  // A control transfer is a Setup Stage TRB, a Data Stage (a Data TRB and Normal TRBs
  // chained to it) when there is data, and a Status Stage TRB (4.11.2.2).
  const unsigned chunks = control && length == 0 ? 0 : chunk_count(addr, length);
  const unsigned total = chunks + (control ? 2 : 0);
  bool first = true;
  e.td_first = e.enq;
  const auto put = [&](trb x) {
    const unsigned at = push(e, x, first);
    if (first)
      first_at_ = at;
    first = false;
  };
  if (control) {
    std::array<std::byte, 8> raw{};
    t.setup.encode(raw);
    trb setup{};
    std::memcpy(&setup.parameter, raw.data(), 8);
    setup.status = 8;
    setup.control = ctl::type(trb_type::setup) | ctl::idt |
                    (length == 0 ? ctl::trt_none
                     : in        ? ctl::trt_in
                                 : ctl::trt_out);
    put(setup);
  }
  std::uint32_t done_bytes = 0;
  for (unsigned c = 0; c < chunks; ++c) {
    const std::uint64_t at = addr + done_bytes;
    const std::uint32_t n =
        length == 0 ? 0
                    : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                          length - done_bytes, max_trb_bytes - (at & (max_trb_bytes - 1))));
    done_bytes += n;
    const std::uint32_t left = length - done_bytes;
    trb x{at, transfer_status(n, (left + p.max_packet - 1) / p.max_packet), 0};
    const bool last = c + 1 == chunks;
    if (control && c == 0)
      x.control = ctl::type(trb_type::data) | (in ? ctl::dir_in : 0);
    else
      x.control = ctl::type(trb_type::normal);
    x.control |= ctl::isp;
    if (!last)
      x.control |= ctl::chain;
    if (!control && last)
      x.control |= ctl::ioc;
    put(x);
  }
  if (control) {
    const bool status_in = length == 0 || !in;
    put({0, 0, ctl::type(trb_type::status) | ctl::ioc | (status_in ? ctl::dir_in : 0)});
  }
  e.td_count = static_cast<std::uint16_t>(total);
  // The controller sees the TD once its first TRB's cycle bit is flipped.
  barrier::dma_rmb(); // what was read of an IN buffer before, before it goes back
  barrier::dma_wmb(); // the TD's other TRBs before its first cycle bit
  e.ring[first_at_].control ^= ctl::cycle;
  e.queued = true;
  e.set_aside = false;
  barrier::dma_wmb(); // the cycle bit before the doorbell
  wr(db_ + 4 * s.id, d);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
unsigned host<B, Dma, A>::chunk_count(std::uint64_t addr, std::uint32_t length) noexcept {
  if (length == 0)
    return 1; // a zero-length OUT (or a control transfer's absent data stage)
  unsigned n = 0;
  for (std::uint64_t at = addr, end = addr + length; at < end; ++n)
    at = (at | (max_trb_bytes - 1)) + 1;
  return n;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
int host<B, Dma, A>::td_position(const endpoint& e, unsigned i) const noexcept {
  for (unsigned k = 0, at = e.td_first, n = 0; n < ring_trbs; ++n) {
    if (at == ring_trbs - 1) {
      at = 0;
      continue;
    }
    if (k == e.td_count)
      return -1;
    if (at == i)
      return static_cast<int>(k);
    ++k;
    ++at;
  }
  return -1;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
std::uint32_t host<B, Dma, A>::bytes_before(const endpoint& e, int pos) const noexcept {
  std::uint32_t sum = 0;
  for (unsigned k = 0, at = e.td_first; static_cast<int>(k) < pos;) {
    if (at == ring_trbs - 1) {
      at = 0;
      continue;
    }
    const trb& x = e.ring[at];
    const std::uint8_t type = ctl::type_of(x.control);
    if (type == trb_type::normal || type == trb_type::data)
      sum += x.status & 0x1ffff;
    ++k;
    ++at;
  }
  return sum;
}

} // namespace vtr::xhci
