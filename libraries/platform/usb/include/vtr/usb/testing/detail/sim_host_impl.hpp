// The bodies of the simulated USB's member functions (vtr/usb/testing/sim_host.hpp, which
// declares them with their contracts). Part of sim_host.hpp, which includes it at its end;
// included first, it includes sim_host.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/usb/testing/sim_host.hpp> // IWYU pragma: keep

namespace vtr::usb::testing {

inline bytes standard_function::string_descriptor(std::string_view s) {
  bytes b;
  b.push_back(static_cast<std::byte>(2 + 2 * s.size()));
  b.push_back(static_cast<std::byte>(descriptor::string));
  for (char c : s)
    put16(b, static_cast<std::uint8_t>(c));
  return b;
}

inline reply standard_function::control(const setup_packet& s, std::span<const std::byte> out,
                                        bytes& in) {
  ++requests;
  if (stall_everything)
    return stalled();
  if ((s.request_type & 0x60) != request_type::standard)
    return class_request(s, out, in) == reply::ack ? reply::ack : stalled();
  switch (s.request) {
  case request::get_descriptor: {
    const std::uint8_t type = static_cast<std::uint8_t>(s.value >> 8);
    const std::uint8_t index = static_cast<std::uint8_t>(s.value);
    if (stall_descriptor_type && *stall_descriptor_type == type)
      return stalled();
    const bytes* d = nullptr;
    if (type == descriptor::device)
      d = &device_descriptor;
    else if (type == descriptor::configuration && index < configurations.size())
      d = &configurations[index];
    else if (type == descriptor::string && strings.contains(index))
      d = &strings[index];
    if (d == nullptr)
      return stalled();
    in.insert(in.end(), d->begin(), d->end());
    return reply::ack;
  }
  case request::set_address:
    if (s.value > max_address)
      return stalled();
    pending_address_ = static_cast<std::uint8_t>(s.value);
    return reply::ack;
  case request::set_configuration: {
    const auto v = static_cast<std::uint8_t>(s.value);
    bool ok = v == 0;
    for (const auto& c : configurations)
      ok |= c.size() > 5 && std::to_integer<std::uint8_t>(c[5]) == v;
    if (!ok)
      return stalled();
    configuration = v;
    alternates.clear();
    on_configured();
    return reply::ack;
  }
  case request::get_configuration:
    in.push_back(std::byte{configuration});
    return reply::ack;
  case request::set_interface:
    if (configuration == 0 ||
        !on_set_interface(static_cast<std::uint8_t>(s.index), static_cast<std::uint8_t>(s.value)))
      return stalled();
    alternates[static_cast<std::uint8_t>(s.index)] = static_cast<std::uint8_t>(s.value);
    return reply::ack;
  case request::clear_feature:
    if (s.request_type == request_type::to_endpoint && s.value == feature_endpoint_halt)
      on_clear_halt(static_cast<std::uint8_t>(s.index));
    return reply::ack;
  default:
    return stalled();
  }
}

inline void standard_function::after_status() {
  if (pending_address_) {
    address = *pending_address_;
    pending_address_.reset();
  }
}

inline void standard_function::bus_reset() {
  function::bus_reset();
  configuration = 0;
  alternates.clear();
  pending_address_.reset();
}

inline void ecm_model::notify_connection(bool up) {
  bytes n;
  put(n, {0xa1, notify_network_connection, up ? 1u : 0u, 0, 0, 0, 0, 0});
  notifications.push_back(n);
}

inline reply ecm_model::in(std::uint8_t ep, std::size_t max, bytes& data) {
  data.clear();
  if (ep == 1 && configuration == 2 && o_.notify_endpoint) {
    if (halted_notify)
      return reply::stall;
    if (notifications.empty())
      return reply::nak;
    auto n = notifications.front();
    notifications.pop_front();
    data.assign(n.begin(), n.begin() + static_cast<std::ptrdiff_t>(std::min(max, n.size())));
    return reply::ack;
  }
  if (ep != 2 || !data_on())
    return reply::stall;
  if (stall_bulk_in || halted_in)
    return reply::stall;
  if (!raw_to_host.empty()) {
    data = raw_to_host.front();
    raw_to_host.pop_front();
    return reply::ack;
  }
  if (to_host.empty()) {
    ++bulk_in_naks;
    return reply::nak;
  }
  const bytes& f = to_host.front();
  const std::size_t n = std::min<std::size_t>({max, o_.bulk_packet, f.size() - in_at_});
  data.assign(f.begin() + static_cast<std::ptrdiff_t>(in_at_),
              f.begin() + static_cast<std::ptrdiff_t>(in_at_ + n));
  in_at_ += n;
  // A frame ends with a short packet; one whose length is a multiple of the packet
  // size ends with a zero-length one after its last full packet.
  if (in_at_ == f.size() && (n < o_.bulk_packet || zlp_due_)) {
    to_host.pop_front();
    in_at_ = 0;
    zlp_due_ = false;
  } else if (in_at_ == f.size()) {
    zlp_due_ = true;
  }
  return reply::ack;
}

inline reply ecm_model::out(std::uint8_t ep, std::span<const std::byte> packet) {
  if (ep != 2 || !data_on() || halted_out)
    return reply::stall;
  if (error_bulk_out)
    return reply::error;
  if (nak_bulk_out) {
    ++bulk_out_naks;
    return reply::nak;
  }
  if (packet.size() > o_.bulk_packet)
    return reply::error;
  out_frame_.insert(out_frame_.end(), packet.begin(), packet.end());
  if (packet.size() < o_.bulk_packet) {
    if (packet.empty())
      ++zero_length_out;
    if (!out_frame_.empty() || packet.empty())
      from_host.push_back(out_frame_);
    out_frame_.clear();
  }
  return reply::ack;
}

inline void ecm_model::bus_reset() {
  standard_function::bus_reset();
  in_at_ = 0;
  zlp_due_ = false;
  out_frame_.clear();
}

inline reply ecm_model::class_request(const setup_packet& s, std::span<const std::byte>, bytes&) {
  if (s.request == request_set_ethernet_packet_filter &&
      s.request_type == (request_type::class_ | request_type::to_interface) && s.index == 0 &&
      configuration == 2) {
    ++filter_requests;
    if (o_.refuse_filter)
      return reply::stall;
    filter = s.value;
    return reply::ack;
  }
  return reply::stall;
}

inline bool ecm_model::on_set_interface(std::uint8_t iface, std::uint8_t alt) {
  if (configuration != 2)
    return false;
  return (iface == 0 && alt == 0) || (iface == 1 && alt <= 1);
}

inline void ecm_model::on_clear_halt(std::uint8_t ep) {
  ++halts_cleared;
  if (ep == 0x82)
    halted_in = false;
  else if (ep == 0x02)
    halted_out = false;
  else if (ep == 0x81)
    halted_notify = false;
}

inline void ecm_model::build() {
  device_descriptor.clear();
  put(device_descriptor, {18, descriptor::device, 0x00, 0x02, class_communications, 0, 0,
                          max_packet0, 0x25, 0x05, 0xa2, 0xa4, 0, 0, 1, 2, 3, 2});
  bytes vendor;
  put(vendor, {9, descriptor::configuration, 0, 0, 1, 1, 0, 0xc0, 0x32});
  put(vendor, {9, descriptor::interface, 0, 0, 2, 0xff, 0, 0, 0});
  put(vendor, {7, descriptor::endpoint, 0x81, 2, 64, 0, 0});
  put(vendor, {7, descriptor::endpoint, 0x01, 2, 64, 0, 0});
  fix_total(vendor);
  bytes ecm;
  put(ecm, {9, descriptor::configuration, 0, 0, 2, 2, 0, 0xc0, 0x32});
  put(ecm, {9, descriptor::interface, 0, 0, o_.notify_endpoint ? 1u : 0u, class_communications,
            subclass_ethernet, 0, 0});
  put(ecm, {5, descriptor::cs_interface, subtype_header, 0x10, 0x01});
  put(ecm, {5, descriptor::cs_interface, subtype_union, 0, 1});
  put(ecm, {13, descriptor::cs_interface, subtype_ethernet, 4, 0, 0, 0, 0,
            static_cast<unsigned>(o_.max_segment & 0xff),
            static_cast<unsigned>(o_.max_segment >> 8), 0, 0, 0});
  if (o_.notify_endpoint)
    put(ecm, {7, descriptor::endpoint, 0x81, 3, 16, 0, 5});
  put(ecm, {9, descriptor::interface, 1, 0, 0, class_data, 0, 0, 0});
  put(ecm, {9, descriptor::interface, 1, 1, 2, class_data, 0, 0, 0});
  put(ecm, {7, descriptor::endpoint, 0x82, 2, static_cast<unsigned>(o_.bulk_packet & 0xff),
            static_cast<unsigned>(o_.bulk_packet >> 8), 0});
  put(ecm, {7, descriptor::endpoint, 0x02, 2, static_cast<unsigned>(o_.bulk_packet & 0xff),
            static_cast<unsigned>(o_.bulk_packet >> 8), 0});
  fix_total(ecm);
  configurations = {vendor, ecm};
  bytes langs;
  put(langs, {4, descriptor::string, 0x09, 0x04});
  strings[0] = langs;
  strings[1] = string_descriptor("vtr");
  strings[2] = string_descriptor("simulated ECM");
  strings[3] = string_descriptor("0001");
  char hex[13] = {};
  static constexpr char digits[] = "0123456789ABCDEF";
  for (int i = 0; i < 6; ++i) {
    hex[2 * i] = digits[o_.mac.bytes[i] >> 4];
    hex[2 * i + 1] = digits[o_.mac.bytes[i] & 15];
  }
  strings[4] = string_descriptor(o_.mac_string ? o_.mac_string : hex);
}

inline hub_model::hub_model(std::uint8_t ports) : ports_(ports) {
  put(device_descriptor, {18, descriptor::device, 0x00, 0x02, class_hub, 0, 0, max_packet0, 0x09,
                          0x04, 0xaa, 0x55, 0x01, 0x01, 0, 0, 0, 1});
  bytes c;
  put(c, {9, descriptor::configuration, 25, 0, 1, 1, 0, 0xe0, 0});
  put(c, {9, descriptor::interface, 0, 0, 1, class_hub, 0, 0, 0});
  put(c, {7, descriptor::endpoint, 0x81, 3, 2, 0, 0xff});
  configurations = {c};
  strings[0] = bytes{std::byte{4}, std::byte{descriptor::string}, std::byte{0x09}, std::byte{0x04}};
}

inline void hub_model::plug(std::uint8_t p, function* f) {
  port_[p].child = f;
  port_[p].c_connection = true;
  port_[p].enabled = false;
}

inline void hub_model::unplug(std::uint8_t p) {
  port_[p].child = nullptr;
  port_[p].enabled = false;
  port_[p].c_connection = true;
}

inline void hub_model::set_over_current(std::uint8_t number, bool on) {
  port& at = port_[number];
  at.over_current = on;
  at.c_over_current = true;
  if (on)
    at.powered = at.enabled = false;
}

inline reply hub_model::in(std::uint8_t ep, std::size_t max, bytes& data) {
  data.clear();
  if (configuration == 0 || ep != 1 || halted_changes || stall_changes)
    return reply::stall;
  if (error_changes)
    return reply::error;
  if (forced_report) {
    ++reports;
    data = *forced_report;
    return reply::ack;
  }
  unsigned bits = hub_change != 0;
  for (std::uint8_t i = 1; i <= ports_; ++i)
    bits |= unsigned{port_[i].changed()} << i;
  if (bits == 0) {
    ++change_naks;
    return reply::nak;
  }
  ++reports;
  for (std::size_t i = 0; i < (std::size_t{ports_} + 8) / 8 && i < max; ++i)
    data.push_back(static_cast<std::byte>(bits >> (8 * i) & 0xff));
  return reply::ack;
}

inline void hub_model::bus_reset() {
  standard_function::bus_reset();
  for (auto& p : port_) {
    p.powered = p.enabled = p.resetting = false;
    if (p.child)
      p.child->bus_reset();
  }
}

inline function* hub_model::find(std::uint8_t addr) {
  if (addr == address)
    return this;
  for (std::uint8_t i = 1; i <= ports_; ++i)
    if (port_[i].child && port_[i].enabled && port_[i].powered)
      if (function* f = port_[i].child->find(addr))
        return f;
  return nullptr;
}

inline reply hub_model::class_request(const setup_packet& s, std::span<const std::byte>,
                                      bytes& in) {
  const bool to_port = (s.request_type & 0x1f) == request_type::to_other;
  if (s.request == request::get_descriptor && s.value >> 8 == descriptor::hub) {
    if (stall_hub_descriptor)
      return reply::stall;
    const std::uint8_t len = static_cast<std::uint8_t>(7 + 2 * ((ports_ + 8) / 8));
    put(in, {len, descriptor::hub, ports_, 0x09, 0x00, 10, 0});
    for (int i = 0; i < 2 * ((ports_ + 8) / 8); ++i)
      in.push_back(i < (ports_ + 8) / 8 ? std::byte{0x00} : std::byte{0xff});
    return reply::ack;
  }
  if (!to_port && s.request == request::get_status && configuration != 0) {
    ++hub_status_reads;
    put16(in, hub_status);
    put16(in, hub_change);
    return reply::ack;
  }
  if (!to_port && s.request == request::clear_feature && s.value < 2 && configuration != 0) {
    hub_change &= static_cast<std::uint16_t>(~(1u << s.value));
    return reply::ack;
  }
  if (!to_port || s.index == 0 || s.index > ports_ || configuration == 0)
    return reply::stall;
  port& p = port_[s.index];
  switch (s.request) {
  case request::get_status: {
    ++status_reads;
    if (p.failing_reads > 0) {
      --p.failing_reads;
      return reply::stall;
    }
    if (p.resetting && !reset_sticks && --p.polls_left <= 0) {
      p.resetting = false;
      p.enabled = p.child != nullptr && !reset_disables;
      p.c_reset = true;
    }
    std::uint16_t st = 0, ch = 0;
    if (p.child && p.powered) // a port without power sees no connection
      st |= 1u << 0;
    if (p.enabled)
      st |= 1u << 1;
    if (p.over_current)
      st |= 1u << 3;
    if (p.resetting)
      st |= 1u << 4;
    if (p.powered)
      st |= 1u << 8;
    if (p.child && p.child->speed == usb::speed::low)
      st |= 1u << 9;
    if (p.child && p.child->speed == usb::speed::high)
      st |= 1u << 10;
    if (p.c_connection)
      ch |= 1u << 0;
    if (p.c_enable)
      ch |= 1u << 1;
    if (p.c_over_current)
      ch |= 1u << 3;
    if (p.c_reset)
      ch |= 1u << 4;
    put16(in, st);
    put16(in, ch);
    return reply::ack;
  }
  case request::set_feature:
    if (s.value == hub_feature::port_power) {
      p.c_connection |= !p.powered && p.child != nullptr;
      p.powered = true;
      return reply::ack;
    }
    if (s.value == hub_feature::port_reset && p.powered) {
      ++resets;
      p.resetting = true;
      p.enabled = false;
      p.polls_left = reset_polls;
      if (p.child)
        p.child->bus_reset();
      return reply::ack;
    }
    return reply::stall;
  case request::clear_feature:
    if (s.value == hub_feature::c_port_connection)
      p.c_connection = false;
    else if (s.value == hub_feature::c_port_enable)
      p.c_enable = false;
    else if (s.value == hub_feature::c_port_over_current)
      p.c_over_current = false;
    else if (s.value == hub_feature::c_port_reset)
      p.c_reset = false;
    else if (s.value == hub_feature::port_enable) {
      p.enabled = false;
      ++disables;
    } else
      return reply::stall;
    return reply::ack;
  case request_clear_tt_buffer:
    if (speed != usb::speed::high || s.index != 1 || stall_tt_clears) // one TT: number 1
      return reply::stall;
    tt_clears.push_back(s.value);
    return reply::ack;
  default:
    return reply::stall;
  }
}

inline void sim_host::set_port_reset(bool on) {
  if (on) {
    enabled_ = false;
    resetting_ = true;
  } else if (resetting_) {
    resetting_ = false;
    if (f_ != nullptr) {
      f_->bus_reset();
      enabled_ = true;
    }
  }
}

inline bool sim_host::poll() noexcept {
  bool progress = false;
  for (auto& c : run_) {
    if (c.t == nullptr)
      continue;
    if (c.t->cancel_requested && !holds_on) {
      finish(c, std::unexpected(io::error::canceled));
      progress = true;
      continue;
    }
    if (!hang)
      progress |= step(c);
  }
  for (std::size_t i = 0; i < channels_ && i < run_.size(); ++i) {
    if (run_[i].t != nullptr)
      continue;
    transfer* t = q_.next();
    if (t == nullptr)
      break;
    run_[i] = chan{t};
    ++started;
    start_order.push_back(t);
    std::uint64_t n = 0;
    for (auto& c : run_)
      n += c.t != nullptr;
    max_running = std::max(max_running, n);
    progress = true;
    if (fail_next > 0) {
      --fail_next;
      t->p->in_doubt = t->p->in_doubt || fail_in_doubt;
      finish(run_[i], std::unexpected(fail_with));
    } else {
      begin(run_[i]);
    }
  }
  progress |= q_.reap_canceled();
  progress |= q_.deliver();
  return progress;
}

inline void sim_host::shutdown() noexcept {
  for (auto& c : run_)
    if (c.t != nullptr)
      finish(c, std::unexpected(io::error::closed));
  q_.fail_pending(io::error::closed);
  q_.deliver();
}

inline unsigned sim_host::running() const noexcept {
  unsigned n = 0;
  for (const auto& c : run_)
    n += c.t != nullptr;
  return n;
}

inline function* sim_host::target(const transfer& t) {
  if (!enabled_ || f_ == nullptr)
    return nullptr;
  return f_->find(t.p->address);
}

inline void sim_host::begin(chan& c) {
  transfer& t = *c.t;
  const pipe& p = *t.p;
  const bool in = p.type == transfer_type::control ? t.setup.in() : p.dir == direction::in;
  if (check_dma_lines && in &&
      (reinterpret_cast<std::uintptr_t>(t.buffer.storage()) % 64 != 0 ||
       t.buffer.capacity() % 64 != 0))
    ++dma_line_faults;
  if (p.type == transfer_type::control) {
    if (t.setup.in() ? t.buffer.tailroom() < control_in_room(p, t.setup.length)
                     : t.buffer.size() != t.setup.length)
      finish(c, std::unexpected(io::error::invalid_argument));
    return;
  }
  if (p.dir == direction::in) {
    t.requested = in_request_size(p, t.buffer.empty() ? 0 : t.buffer.tailroom());
    if (t.requested == 0)
      finish(c, std::unexpected(io::error::invalid_argument));
  } else {
    t.requested = t.buffer.size();
    t.untouched = true; // until step() has sent a packet
  }
}

inline bool sim_host::step(chan& c) {
  transfer& t = *c.t;
  pipe& p = *t.p;
  function* f = target(t);
  if (f == nullptr) {
    finish(c, std::unexpected(io::error::not_connected));
    return true;
  }
  ++packets;
  if (p.type == transfer_type::control) {
    if (t.stage == 0) { // SETUP and the data stage
      c.in.clear();
      const auto out = t.setup.in() ? std::span<const std::byte>() : t.buffer.bytes();
      const reply answer = f->control(t.setup, out, c.in);
      if (answer == reply::nak) {
        ++naks;
        return false;
      }
      if (answer != reply::ack) {
        finish(c, std::unexpected(answer == reply::stall ? io::error::unsupported
                                                         : io::error::io_failure));
        return true;
      }
      reset_toggles(f, t.setup);
      t.stage = 1;
      return true;
    }
    std::size_t n = 0;
    if (t.setup.in()) {
      n = std::min<std::size_t>(c.in.size(), t.setup.length);
      if (n > 0)
        std::memcpy(t.buffer.append(static_cast<std::uint32_t>(n)).data(), c.in.data(), n);
    } else {
      n = t.setup.length;
    }
    f->after_status();
    finish(c, n);
    return true;
  }
  if (p.dir == direction::in) {
    bytes pkt;
    const reply r = f->in(p.endpoint, p.max_packet, pkt);
    if (r == reply::nak) {
      ++naks;
      if (p.type == transfer_type::interrupt) {
        finish(c, std::unexpected(io::error::timed_out));
        return true;
      }
      return false;
    }
    if (r != reply::ack) {
      finish(c,
             std::unexpected(r == reply::stall ? io::error::unsupported : io::error::io_failure));
      return true;
    }
    if (pkt.size() > p.max_packet || pkt.size() > t.requested - c.at) {
      finish(c, std::unexpected(io::error::message_too_long));
      return true;
    }
    bool& sent = device_toggle(f, 0x80 | p.endpoint);
    const bool repeat = sent != p.toggle;
    sent = !sent;
    if (repeat) { // the host takes it for one it has: acknowledged and lost (8.6.4)
      ++toggle_mismatches;
      return true;
    }
    if (!pkt.empty()) // a zero-length packet: nothing to copy, and its data() may be null
      std::memcpy(t.buffer.append(static_cast<std::uint32_t>(pkt.size())).data(), pkt.data(),
                  pkt.size());
    c.at += pkt.size();
    p.toggle = !p.toggle;
    p.in_doubt = false;
    if (pkt.size() < p.max_packet || c.at == t.requested)
      finish(c, c.at);
    return true;
  }
  // OUT: the next packet (an empty transfer is one zero-length packet).
  const std::size_t n = std::min<std::size_t>(p.max_packet, t.buffer.size() - c.at);
  const bool repeat = device_toggle(f, p.endpoint) != p.toggle;
  // The device acknowledges a repeat and drops it (8.6.4).
  const reply r = repeat ? reply::ack : f->out(p.endpoint, t.buffer.bytes().subspan(c.at, n));
  if (r == reply::nak) {
    ++naks;
    return false;
  }
  if (r == reply::stall) {
    finish(c, std::unexpected(io::error::unsupported));
    return true;
  }
  t.untouched = false; // taken, or an error that may have been the acknowledgement's
  if (r != reply::ack) {
    finish(c, std::unexpected(io::error::io_failure));
    return true;
  }
  if (repeat)
    ++toggle_mismatches;
  else
    device_toggle(f, p.endpoint) = !p.toggle;
  c.at += n;
  p.toggle = !p.toggle;
  if (c.at == t.buffer.size())
    finish(c, c.at);
  return true;
}

inline void sim_host::reset_toggles(function* f, const setup_packet& s) {
  if (s.request_type == request_type::to_endpoint && s.request == request::clear_feature &&
      s.value == feature_endpoint_halt)
    device_toggle(f, static_cast<std::uint8_t>(s.index)) = false;
  else if ((s.request_type == request_type::to_device && s.request == request::set_configuration) ||
           (s.request_type == request_type::to_interface && s.request == request::set_interface))
    std::erase_if(device_toggles_, [f](const auto& e) { return e.first.first == f; });
}

inline void sim_host::finish(chan& c, io::result<std::size_t> r) {
  transfer* t = c.t;
  c = chan{};
  q_.finish(*t, std::move(r));
}

} // namespace vtr::usb::testing
