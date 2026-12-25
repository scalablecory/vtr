// The bodies of xhci::host's member functions for the event ring, what each event changes
// in the driver's view, and the teardown (vtr/xhci/xhci.hpp, which declares them with
// their contracts; the rest is in xhci_impl.hpp). Part of xhci.hpp, which includes it at
// its end; included first, it includes xhci.hpp, which then finishes this file's
// definitions.
#pragma once

#include <vtr/xhci/xhci.hpp> // IWYU pragma: keep

namespace vtr::xhci {

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::read_events() noexcept {
  bool any = false;
  for (unsigned n = 0; n < event_trbs; ++n) {
    const trb& raw = mem_->events[ev_deq_];
    if (((raw.control & ctl::cycle) != 0) != ev_cycle_)
      break;
    barrier::dma_rmb(); // the cycle bit before the other words
    const trb copy = raw;
    any = true;
    if (++ev_deq_ == event_trbs) {
      ev_deq_ = 0;
      ev_cycle_ = !ev_cycle_;
    }
    on_event(parse_event(copy));
    if (!ready_)
      return true;
  }
  if (any) {
    barrier::dma_rmb(); // the events read before their slots are returned
    wr64(rt_ + rt::interrupter + rt::erdp, bus_of(&mem_->events[ev_deq_]) | bits::erdp_ehb);
  }
  return any;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::on_event(const event& ev) noexcept {
  switch (ev.kind) {
  case trb_type::transfer_event:
    on_transfer(ev);
    return;
  case trb_type::command_completion:
    on_command(ev);
    return;
  case trb_type::port_status_change:
    if (ev.port == 0 || ev.port > ports_) {
      ++stats_.stray_events;
      return;
    }
    on_port(ev.port);
    return;
  case trb_type::host_controller_event:
    if (ev.code == cc::event_ring_full)
      ++stats_.event_ring_full;
    else
      ++stats_.unknown_events;
    return;
  default:
    ++stats_.unknown_events;
    return;
  }
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
auto host<B, Dma, A>::by_id(std::uint8_t id) noexcept -> slot* {
  if (id == 0)
    return nullptr;
  for (slot* s : slots_)
    if (s != nullptr && s->id == id)
      return s;
  return nullptr;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::on_transfer(const event& ev) noexcept {
  slot* s = by_id(ev.slot);
  if (s == nullptr || ev.endpoint == 0 || ev.event_data) {
    ++stats_.stray_events;
    return;
  }
  endpoint& e = s->ep[ev.endpoint];
  if (e.current == nullptr || !e.queued || e.done || e.ring == nullptr) {
    ++stats_.stray_events;
    return;
  }
  const std::uint64_t r0 = ring_at(e, 0);
  if (ev.pointer < r0 || ev.pointer >= r0 + ring_trbs * sizeof(trb) || (ev.pointer - r0) % 16) {
    ++stats_.stray_events;
    return;
  }
  const unsigned idx = static_cast<unsigned>((ev.pointer - r0) / 16);
  const int pos = td_position(e, idx);
  if (pos < 0) {
    ++stats_.stray_events;
    return;
  }
  const trb& x = e.ring[idx];
  const std::uint8_t type = ctl::type_of(x.control);
  const std::uint32_t len = x.status & 0x1ffff;
  const usb::transfer& t = *e.current;
  const bool control = t.p->type == usb::transfer_type::control;
  const bool last = pos + 1 == e.td_count;
  switch (ev.code) {
  case cc::success:
  case cc::short_packet: {
    const bool data = type == trb_type::normal || type == trb_type::data;
    if (ev.code == cc::short_packet)
      ++stats_.short_packets;
    const std::uint32_t residue = std::min(ev.residue, len);
    if (data && (ev.code == cc::short_packet || last)) {
      e.moved = bytes_before(e, pos) + (len - residue);
      e.short_seen = ev.code == cc::short_packet;
    }
    if (control && !last)
      return; // the status stage's event ends the TD
    if (!control && !last && ev.code != cc::short_packet)
      return; // a success on a TRB before the last: not the TD's end
    if (control && !e.short_seen)
      e.moved = t.setup.length;
    else if (!control && !e.short_seen && !data)
      e.moved = t.requested;
    td_done(*s, ev.endpoint, std::size_t{e.moved});
    return;
  }
  case cc::stopped:
    e.moved = bytes_before(e, pos) + (len - std::min(ev.residue, len));
    // (Of a zero-length TD the residue says nothing.)
    e.current->untouched = len != 0 && e.moved == 0;
    return; // the Stop Endpoint's own completion ends the TD
  case cc::stopped_length_invalid:
    e.moved = bytes_before(e, pos);
    return;
  case cc::stopped_short_packet:
    e.moved = std::max<std::uint32_t>(ev.residue, 1); // a packet came, be it an empty one
    return;
  case cc::stall:
    ++stats_.stalls;
    e.current->untouched = len != 0 && pos == 0 && ev.residue == len;
    halted(e, io::error::unsupported, false);
    return;
  case cc::babble:
    ++stats_.babble;
    halted(e, io::error::message_too_long, true);
    return;
  case cc::transaction:
  case cc::split_transaction:
    ++stats_.transaction_errors;
    halted(e, io::error::io_failure, true);
    return;
  default:
    // TRB, data buffer, resource and other errors: stop the endpoint, then move past.
    ++stats_.other_errors;
    e.done = true;
    e.result = std::unexpected(io::error::io_failure);
    e.need_stop = true;
    e.need_dequeue = true;
    return;
  }
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::halted(endpoint& e, io::error why, bool keep_toggle) noexcept {
  e.done = true;
  e.result = std::unexpected(why);
  e.need_stop = false; // a halted endpoint is not stopped
  e.need_reset = true;
  e.reset_tsp = keep_toggle;
  e.need_dequeue = true;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::td_done(slot& s, unsigned d, std::size_t moved) noexcept {
  endpoint& e = s.ep[d];
  usb::transfer& t = *e.current;
  e.done = true;
  if (e.need_stop) // a stop asked for lost the race: the data is delivered
    e.need_stop = false;
  if (e.mapped)
    dma_->unmap(t.buffer,
                e.in ? machine::dma_read_direction(t.buffer) : machine::dma_direction::to_device);
  e.mapped = false;
  const bool control = t.p->type == usb::transfer_type::control;
  if (e.in) {
    const std::uint32_t cap = control ? std::min<std::uint32_t>(t.setup.length, t.buffer.tailroom())
                                      : t.buffer.tailroom();
    moved = std::min<std::size_t>(moved, cap);
    t.buffer.commit(static_cast<std::uint32_t>(moved));
  }
  e.result = moved;
  if (control)
    snoop(s, e, t, moved);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::snoop(slot& s, endpoint& e, const usb::transfer& t,
                            std::size_t moved) noexcept {
  const usb::setup_packet& r = t.setup;
  const auto data = t.buffer.bytes().last(std::min<std::size_t>(moved, t.buffer.size()));
  const std::uint8_t type = static_cast<std::uint8_t>(r.value >> 8);
  if (r.request_type == usb::request_type::in && r.request == usb::request::get_descriptor) {
    if (type == usb::descriptor::device && data.size() >= 7) {
      s.dev_class = std::to_integer<std::uint8_t>(data[4]);
      s.dev_protocol = std::to_integer<std::uint8_t>(data[6]);
    } else if (type == usb::descriptor::configuration) {
      read_config_map(s, data);
    }
    return;
  }
  if (r.request_type == (usb::request_type::in | usb::request_type::class_) &&
      r.request == usb::request::get_descriptor && type == usb::descriptor::hub) {
    if (const auto h = usb::parse_hub_descriptor(data)) {
      s.hub_ports = h->ports;
      s.ttt = static_cast<std::uint8_t>((h->characteristics >> 5) & 3);
      s.mtt = s.speed == usb::speed::high && s.dev_protocol == 2;
      s.hub = true; // what the Configure Endpoint below tells the controller
      e.need_hub = true;
    }
    return;
  }
  if (r.request_type == usb::request_type::to_device &&
      r.request == usb::request::set_configuration) {
    s.config = nullptr;
    for (const auto& m : s.maps)
      if (m.value != 0 && m.value == (r.value & 0xff))
        s.config = &m;
    e.need_deconfigure = true;
  }
  if (const std::uint32_t reset = resets_toggles(s, r)) {
    mark_stale(s, reset);
    return;
  }
  if (to_hub_port(s, r)) {
    const auto port = static_cast<std::uint8_t>(r.index);
    const bool reset = resets_hub_port(s, r);
    const bool disable =
        r.request == usb::request::clear_feature && r.value == usb::hub_feature::port_enable;
    if (!reset && !disable)
      return;
    const int me = s.index;
    doom([&](const slot& c) { return c.where.parent == me && c.where.parent_port == port; });
    if (reset && !s.doomed) // (a hub that left before this event was read)
      expect_behind(s, me, port);
  }
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::expect_behind(const slot& s, int me, std::uint8_t port) noexcept {
  if (s.where.tier >= 5) {
    ++stats_.no_route;
    return;
  }
  path w;
  w.root_port = s.where.root_port;
  w.route = s.where.route | (std::uint32_t{port} << (4 * s.where.tier));
  w.tier = static_cast<std::uint8_t>(s.where.tier + 1);
  w.parent = static_cast<std::int8_t>(me);
  w.parent_port = port;
  if (s.speed == usb::speed::high) {
    w.tt_slot = s.id;
    w.tt_port = port;
  } else {
    w.tt_slot = s.where.tt_slot;
    w.tt_port = s.where.tt_port;
  }
  pending_ = attach{true, w};
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
std::uint32_t host<B, Dma, A>::resets_toggles(const slot& s, const usb::setup_packet& r) noexcept {
  constexpr std::uint32_t all = ~std::uint32_t{3}; // DCI 2 to 31
  if (r.request_type == usb::request_type::to_device &&
      r.request == usb::request::set_configuration)
    return all;
  if (r.request_type == usb::request_type::to_interface &&
      r.request == usb::request::set_interface) {
    if (s.config == nullptr)
      return all;
    std::uint32_t found = 0;
    for (unsigned d = 2; d < 32; ++d)
      if (s.config->iface[d] == static_cast<std::uint8_t>(r.index))
        found |= 1u << d;
    return found;
  }
  if (r.request_type == usb::request_type::to_endpoint &&
      r.request == usb::request::clear_feature && r.value == usb::feature_endpoint_halt) {
    const auto address = static_cast<std::uint8_t>(r.index);
    return all & 1u << dci_of(address & 0x0f,
                              (address & 0x80) ? usb::direction::in : usb::direction::out,
                              usb::transfer_type::bulk);
  }
  return 0;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::set_aside(slot& s, std::uint32_t endpoints) noexcept {
  bool quiet = true;
  for (unsigned d = 2; d < 32; ++d) {
    endpoint& e = s.ep[d];
    if (!(endpoints & (1u << d)) || !e.queued || (e.done && !e.need_stop))
      continue;
    quiet = false;
    if (!e.need_stop && !e.cmd_busy)
      e.need_stop = e.set_aside = true;
  }
  return quiet;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::mark_stale(slot& s, std::uint32_t endpoints) noexcept {
  for (unsigned d = 2; d < 32; ++d)
    if (s.ep[d].configured && !s.ep[d].stale && (endpoints & (1u << d))) {
      s.ep[d].stale = true;
      ++stats_.stale_marks;
    }
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::read_config_map(slot& s, std::span<const std::byte> data) noexcept {
  const auto head = usb::parse_configuration_header(data);
  if (!head || head->total_length != data.size())
    return;
  config_map m;
  m.value = head->value;
  m.iface.fill(0xff);
  usb::descriptor_walker w(data);
  std::uint8_t iface = 0xff;
  while (const auto v = w.next()) {
    if (const auto i = usb::parse_interface(*v))
      iface = i->number;
    else if (v->type == usb::descriptor::endpoint && v->bytes.size() >= 7) {
      const std::uint8_t a = std::to_integer<std::uint8_t>(v->bytes[2]);
      if ((a & 0x0f) != 0)
        m.iface[dci_of(a & 0x0f, (a & 0x80) ? usb::direction::in : usb::direction::out,
                       usb::transfer_type::bulk)] = iface;
    }
  }
  for (auto& old : s.maps)
    if (old.value == m.value) {
      old = m;
      return;
    }
  s.maps[s.next_map] = m;
  s.next_map = static_cast<std::uint8_t>((s.next_map + 1) % s.maps.size());
  if (s.config != nullptr && s.config->value != s.maps[0].value &&
      s.config->value != s.maps[1].value)
    s.config = nullptr;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::on_command(const event& ev) noexcept {
  if (!cmd_.active || ev.pointer != cmd_.at) {
    ++stats_.stray_events;
    return;
  }
  const command c = cmd_;
  cmd_.active = false;
  const bool ok = ev.code == cc::success;
  if (!ok)
    ++stats_.command_failures;
  if (c.slot < 0)
    return;
  slot& s = *slots_[c.slot]; // (a record outlives every command that names it)
  endpoint* e = c.dci != 0 ? &s.ep[c.dci] : nullptr;
  if (e != nullptr)
    e->cmd_busy = false;
  switch (c.kind) {
  case trb_type::enable_slot:
    if (ok && ev.slot >= 1 && ev.slot <= slots_en_ && by_id(ev.slot) == nullptr) {
      s.id = ev.slot;
      s.st = slot_state::enabled;
      ++stats_.slots_enabled;
      mem_->dcbaa[s.id] = s.at; // its context, all zero since the record was taken
    } else {
      if (ok) // an ID this driver cannot use: give it back... it has no record to match
        ++stats_.stray_events;
      else
        ++stats_.no_slot;
      s.doom_error = io::error::no_buffer_space;
      s.doomed = true;
      s.st = slot_state::wanted;
    }
    return;
  case trb_type::disable_slot:
    if (!ok && ev.code != cc::slot_not_enabled) {
      fail_controller(); // the slot may still run
      return;
    }
    ++stats_.slots_disabled;
    release(s);
    return;
  case trb_type::address_device:
    if (c.variant == 1) { // BSR=1
      if (ok) {
        s.st = slot_state::default_;
        e->configured = true;
      } else {
        finish_now(s, 1, io::error::not_connected);
        s.doomed = true;
      }
      return;
    }
    if (ok) {
      const std::uint8_t a = static_cast<std::uint8_t>(e->current->setup.value);
      if (addr_[a] != 0 && addr_[a] != c.slot + 1) // the address's old owner goes
        doom([&](const slot& o) { return o.index == addr_[a] - 1; });
      s.st = slot_state::addressed;
      s.address = a;
      if (!s.doomed && s.where.tier == 0 && s.where.root_port == zero_port_)
        zero_port_ = 0;
      addr_[a] = static_cast<std::uint8_t>(c.slot + 1);
      e->configured = true;
      e->need_address = false;
      e->done = true;
      e->result = std::size_t{0};
    } else {
      e->need_address = false;
      finish_now(s, 1,
                 ev.code == cc::transaction ? io::error::io_failure : io::error::not_connected);
    }
    return;
  case trb_type::evaluate_context:
    if (ok)
      s.ep0_mps = e->mps;
    else
      finish_now(s, 1, io::error::io_failure);
    return;
  case trb_type::configure_endpoint:
    on_configured(s, *e, c, ok, ev.code);
    return;
  case trb_type::stop_endpoint:
    on_stopped(*e, ev.code, ep_state(s, c.dci));
    return;
  case trb_type::reset_endpoint:
    e->need_reset = false;
    if (!ok && ev.code != cc::context_state)
      fallback(*e);
    return;
  case trb_type::set_tr_dequeue:
    e->need_dequeue = false;
    if (!ok)
      fallback(*e);
    return;
  default:
    return;
  }
}

// Stop Endpoint's completion, with the endpoint's context as it is now. The TD is the record
// of its doorbell: `done` is set by an event that names one of its TRBs, which the
// controller sends only after it ran them (a TD before it on the ring has other TRBs).
template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::on_stopped(endpoint& e, std::uint8_t code, unsigned state) noexcept {
  if (code == cc::context_state) {
    if (state == ep_ctx::halted) {
      if (!e.need_reset) { // (its event asked for the reset already)
        e.need_reset = true;
        e.reset_tsp = false;
      }
    } else if (state != ep_ctx::error) {
      if (!e.need_stop)
        return; // the TD's own event ended it while the command was on its way
      if (state != ep_ctx::stopped || !e.done) {
        stop_later(e);
        return;
      }
    }
  } else if (code != cc::success && code != cc::slot_not_enabled &&
             code != cc::endpoint_not_enabled) {
    fail_controller(); // the endpoint may still run
    return;
  }
  e.need_stop = false;
  e.need_dequeue = true;
  if (e.done)
    return;
  // The TD did not finish first: it ends here, or waits to be queued again.
  const bool again = e.set_aside && !e.current->cancel_requested;
  if (again && e.moved == 0 && !e.need_reset) {
    ++stats_.set_aside;
    if (e.mapped)
      dma_->unmap(e.current->buffer, e.in ? machine::dma_read_direction(e.current->buffer)
                                          : machine::dma_direction::to_device);
    e.mapped = e.queued = false;
    return;
  }
  e.done = true;
  e.result = std::unexpected(again ? io::error::io_failure : io::error::canceled);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::stop_later(endpoint& e) noexcept {
  ++stats_.stop_retries;
  const time::instant now = clock_.now();
  const auto us = static_cast<std::uint32_t>(now.since_epoch().count_us());
  if (!e.stop_again) {
    e.stop_again = true;
    e.stop_since = us;
  } else if (us - e.stop_since >= static_cast<std::uint32_t>(stop_limit.count_us())) {
    ++stats_.stop_timeouts;
    fail_controller();
    return;
  }
  e.stop_waits = true;
  stop_due_ = now + stop_recheck; // (later for one that waits already: each had its turn)
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::release_stops() noexcept {
  if (stop_due_ == time::instant::max() || clock_.now() < stop_due_)
    return;
  stop_due_ = time::instant::max();
  for (slot* s : slots_)
    if (s != nullptr)
      for (auto& e : s->ep)
        e.stop_waits = false;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::on_configured(slot& s, endpoint& e, const command& c, bool ok,
                                    std::uint8_t code) noexcept {
  if (c.variant == cfg_hub) {
    e.need_hub = false;
    if (ok) {
      ++stats_.hub_updates;
    } else {
      s.hub = s.mtt = false;
      s.hub_ports = 0;
      e.result = std::unexpected(io::error::io_failure);
    }
    return;
  }
  if (c.variant == cfg_drop) {
    e.need_deconfigure = false;
    for (unsigned x = 2; x < 32; ++x) {
      if (!(c.dropped & (1u << x)))
        continue;
      endpoint& o = s.ep[x];
      if (ok)
        free_ring(s, o);
      else
        o.configured = o.stale = true;
    }
    return;
  }
  if (ok) {
    e.configured = true;
    e.stale = false;
    return;
  }
  if (e.configured)
    e.stale = true; // a command that fails changes nothing: its context still names the ring
  else
    free_ring(s, e);
  finish_now(s, c.dci,
             code == cc::bandwidth || code == cc::resource ? io::error::no_buffer_space
                                                           : io::error::io_failure);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::fallback(endpoint& e) noexcept {
  ++stats_.recovery_fallbacks;
  if (e.configured)
    e.stale = true;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::on_port(unsigned n) noexcept {
  ++stats_.port_changes;
  const std::uint32_t v = rd(portsc(n));
  if (v & bits::portsc_changes)
    wr(portsc(n), (v & bits::portsc_preserve) | (v & bits::portsc_changes));
  const bool usable = (v & bits::portsc_ccs) && (v & bits::portsc_ped);
  // A changed connection ends what was there, though a USB 3 port that has another device by
  // now is on again. (The slot of a device that a reset found is made after this event.)
  if ((v & bits::portsc_csc) || (!usable && !(v & bits::portsc_pr)))
    doom([&](const slot& s) { return s.where.root_port == n; });
  // A reset that ends after another port's was begun leaves a device at address 0.
  // (One that got its address has ended its reset, whose event came first.)
  if ((v & bits::portsc_prc) && n != zero_port_)
    disable_port(n);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::free_address_zero(std::uint8_t next) noexcept {
  doom([&](const slot& s) { return s.st != slot_state::addressed; });
  pending_ = attach{};
  if (zero_port_ != 0 && zero_port_ != next)
    disable_port(zero_port_);
  zero_port_ = next;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::disable_port(unsigned n) noexcept {
  const std::uint32_t v = rd(portsc(n));
  if (port_major(n) == 2 && (v & bits::portsc_ped))
    wr(portsc(n), (v & bits::portsc_preserve) | bits::portsc_ped);
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::await_halt() noexcept {
  if (wait([&] { return at_halt(); }, halt_limit))
    return;
  ++stats_.halt_timeouts;
  wedged_ = true;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
bool host<B, Dma, A>::leave_quarantine() noexcept {
  if (!at_halt())
    return false;
  end_quarantine();
  return true;
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::end_quarantine() noexcept {
  wedged_ = false;
  for (slot* s : slots_)
    if (s != nullptr)
      for (auto& e : s->ep)
        if (!e.kept.empty()) {
          dma_->unmap(e.kept, e.kept_dir);
          e.kept = vtr::lease{};
        }
  give_memory();
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
host<B, Dma, A>::~host() {
  shutdown();
  // Wedged: the pages, and the leases kept in the records there, are leaked. The controller
  // may still write to both.
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::halt_and_release() noexcept {
  wr(op_ + op::usbcmd, rd(op_ + op::usbcmd) & ~(bits::cmd_run | bits::cmd_inte));
  await_halt();
  ready_ = false;
  for (slot* s : slots_)
    if (s != nullptr) {
      s->doom_error = io::error::closed;
      release(*s);
    }
  q_.fail_pending(io::error::closed);
  pending_ = attach{};
  cmd_ = command{};
  stop_due_ = time::instant::max();
  give_memory();
}

template <regs::bus B, machine::dma_domain Dma, alloc::allocator A>
void host<B, Dma, A>::give_memory() noexcept {
  if (wedged_)
    return; // the controller may still use it
  for (slot* s : slots_)
    if (s != nullptr)
      give_slot(*s);
  if (pads_ != nullptr)
    give_run(pads_, scratchpad_bytes(), scratchpad_bytes());
  if (mem_ != nullptr)
    give_run(mem_, memory_bytes(), memory_bytes());
  pads_ = nullptr;
  mem_ = nullptr;
}

} // namespace vtr::xhci
