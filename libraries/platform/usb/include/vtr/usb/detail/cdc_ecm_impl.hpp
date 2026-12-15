// The bodies of usb::cdc::ecm_device's member functions and of
// ecm_detail::either_cancel's constructor (vtr/usb/cdc_ecm.hpp, which declares them with
// their contracts). Part of cdc_ecm.hpp, which includes it at its end; included first, it
// includes cdc_ecm.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/usb/cdc_ecm.hpp> // IWYU pragma: keep

namespace vtr::usb::cdc::ecm_detail {

inline either_cancel::either_cancel(io::cancel_token a, io::cancel_token b) noexcept {
  a_.self = b_.self = this;
  if (a.requested() || b.requested()) {
    src_.request_cancel();
    return;
  }
  a.register_callback(a_, &fire);
  b.register_callback(b_, &fire);
}

} // namespace vtr::usb::cdc::ecm_detail

namespace vtr::usb::cdc {

template <host_controller H, io::timer_service T, std::size_t Slots>
inline task<io::result<void>> ecm_device<H, T, Slots>::start(device& d, const ecm_function& f,
                                                             vtr::lease scratch,
                                                             io::cancel_token stop) {
  if (scratch.capacity() < 256 || ready_ || in_flight() != 0)
    co_return std::unexpected(io::error::invalid_argument);
  scratch.clear(); // a control OUT sends the lease's bytes: none here
  auto c = co_await control(*h_, *timers_, d.ep0, set_configuration(f.configuration),
                            std::move(scratch), stop);
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  // The first language of string 0 (9.6.7), then the MAC in it.
  if (auto r = co_await read_string(*h_, *timers_, d, 0, 0, scratch, stop); !r)
    co_return std::unexpected(r.error());
  const auto lang = parse_first_language(scratch.bytes());
  if (!lang)
    co_return std::unexpected(io::error::io_failure);
  if (auto r = co_await read_string(*h_, *timers_, d, f.mac_string, *lang, scratch, stop); !r)
    co_return std::unexpected(r.error());
  const auto mac = parse_mac_string(scratch.bytes());
  if (!mac)
    co_return std::unexpected(io::error::io_failure);
  if (started_ && (*mac != mac_ || f.max_segment != f_.max_segment)) {
    ++stats_.refused; // the stack keeps its address and MTU: not this function's
    co_return std::unexpected(io::error::address_unavailable);
  }
  scratch.clear();
  c = co_await control(*h_, *timers_, d.ep0, set_interface(f.data_interface, f.data_alternate),
                       std::move(scratch), stop);
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  scratch.clear();
  const setup_packet filter{
      request_type::class_ | request_type::to_interface, request_set_ethernet_packet_filter,
      filter_directed | filter_broadcast | filter_all_multicast, f.control_interface, 0};
  c = co_await control(*h_, *timers_, d.ep0, filter, std::move(scratch), stop);
  if (!c.status) {
    if (c.status.error() != io::error::unsupported)
      co_return std::unexpected(c.status.error());
    ++stats_.filter_refused;
  }
  // Nothing of an earlier incarnation is in flight (checked above, and start's own
  // requests are done): the pipes are rebuilt, their toggles at DATA0.
  in_ = endpoint_pipe(d.address, f.bulk_in, d.speed);
  out_ = endpoint_pipe(d.address, f.bulk_out, d.speed);
  if (f.notify)
    notify_ = endpoint_pipe(d.address, *f.notify, d.speed);
  dev_ = &d;
  f_ = f;
  mac_ = *mac;
  discarding_ = false;
  discard_run_ = 0;
  gone_ = false;
  detach_.reset();
  if (started_)
    set_link(true);
  else
    link_up_ = true;
  started_ = true;
  lost_ = false;
  ready_ = true;
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline task<io::result<void>> ecm_device<H, T, Slots>::detach(io::cancel_token stop,
                                                              time::duration limit) {
  if (!started_)
    co_return io::result<void>{};
  if (ready_) {
    ready_ = false;
    lost_ = true;
    ++stats_.detaches;
    set_link(false);
  }
  detach_.request_cancel(); // receives, the notification read, the OUT endpoint's clear
  for (auto& s : tx_) {
    if (s.in_use && !s.cancel.requested()) {
      s.torn = true;
      s.cancel.request_cancel();
    }
  }
  const time::instant give_up = timers_->now() + limit;
  while (in_flight() != 0) {
    if (timers_->now() >= give_up)
      co_return std::unexpected(io::error::timed_out);
    if (auto r = co_await timers_->sleep_until(timers_->now() + detach_poll, stop); !r)
      co_return std::unexpected(r.error());
  }
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline io::packet_capabilities ecm_device<H, T, Slots>::capabilities() const noexcept {
  io::packet_capabilities c;
  c.mtu = static_cast<std::uint16_t>(
      f_.max_segment > ethernet_header ? f_.max_segment - ethernet_header : 0);
  return c;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline std::optional<bool> ecm_device<H, T, Slots>::link_changed() noexcept {
  if (bounced_) {
    bounced_ = false;
    reported_ = !reported_;
    return reported_;
  }
  if (link_up_ == reported_)
    return std::nullopt;
  reported_ = link_up_;
  return link_up_;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline task<void> ecm_device<H, T, Slots>::run(io::cancel_token stop) {
  if (!ready_ || !f_.notify)
    co_return;
  while (!stop.requested()) {
    if (ready_ && f_.notify) {
      ecm_detail::either_cancel cancel(stop, detach_.token());
      ++notify_ops_;
      auto c = co_await submit(*h_, notify_, notify_buf_.borrow(), cancel.token());
      --notify_ops_;
      if (c.status) {
        const auto n = parse_notification(c.buffer.bytes());
        if (!n)
          ++stats_.notify_errors;
        else if (n->code == notify_network_connection)
          set_link(n->value != 0);
      } else if (c.status.error() == io::error::closed ||
                 (c.status.error() == io::error::canceled && stop.requested())) {
        break;
      } else if (c.status.error() == io::error::canceled) {
        // detached: wait for the next start
      } else if (c.status.error() == io::error::unsupported) { // halted: clear it (9.4.5)
        ++stats_.notify_errors;
        notify_.toggle = false;
        ++notify_ops_;
        auto r = co_await control(*h_, *timers_, dev_->ep0, clear_halt(f_.notify->address),
                                  vtr::lease{}, cancel.token());
        --notify_ops_;
        if (r.status)
          ++stats_.halts;
      } else if (c.status.error() != io::error::timed_out) {
        if (c.status.error() == io::error::not_connected)
          gone_ = true;
        ++stats_.notify_errors;
      }
    }
    // Failures wait the period too: an endpoint that fails at once is not a spin.
    co_await io::pause_until(*timers_, timers_->now() + notify_period, stop);
  }
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline ecm_device<H, T, Slots>::receive_awaiter::receive_awaiter(ecm_device* d, vtr::lease l,
                                                                 io::cancel_token t) noexcept
    : d_(d), caller_(t), cancel_(t, d->detach_.token()) {
  t_.self = this;
  t_.p = &d->in_;
  t_.buffer = std::move(l);
  t_.token = cancel_.token();
  t_.on_complete = &done;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline bool ecm_device<H, T, Slots>::receive_awaiter::await_ready() noexcept {
  if (caller_.requested()) {
    result_ = std::unexpected(io::error::canceled);
    return true;
  }
  if (!d_->ready_ || d_->gone_) { // lost: not_connected, so a receive loop retries
    result_ =
        std::unexpected(d_->lost_ || d_->gone_ ? io::error::not_connected : io::error::closed);
    return true;
  }
  if (t_.buffer.empty() || t_.buffer.capacity() < d_->receive_room()) {
    result_ = std::unexpected(io::error::invalid_argument);
    return true;
  }
  t_.buffer.clear();
  return false;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void
ecm_device<H, T, Slots>::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  waiter_ = h;
  ++d_->rx_ops_;
  d_->h_->submit(t_);
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline io::completion<std::size_t> ecm_device<H, T, Slots>::receive_awaiter::await_resume() {
  if (!result_ && result_.error() == io::error::unsupported)
    vtr::raise<vtr::io_failure>(io::error::unsupported);
  return io::packet_received({std::move(result_), std::move(t_.buffer)});
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::receive_awaiter::done(transfer& t) noexcept {
  auto* a = static_cast<node&>(t).self;
  ecm_device& d = *a->d_;
  if (!t.status && t.status.error() == io::error::unsupported && !a->cleared_) {
    // The bulk IN endpoint is halted: DATA0 next, and CLEAR_FEATURE(ENDPOINT_HALT).
    a->cleared_ = true;
    d.in_.toggle = false;
    a->c_.self = a;
    a->c_.p = &d.dev_->ep0;
    a->c_.setup = clear_halt(d.f_.bulk_in.address);
    a->c_.buffer = vtr::lease{};
    a->c_.token = a->t_.token;
    a->c_.on_complete = &cleared;
    d.h_->submit(a->c_);
    return;
  }
  if (d.take(t)) {
    a->finish(std::move(t.status));
  } else {
    t.buffer.clear();
    d.h_->submit(t); // dropped: the next transfer
  }
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::receive_awaiter::cleared(transfer& t) noexcept {
  auto* a = static_cast<node&>(t).self;
  ecm_device& d = *a->d_;
  if (!t.status) { // the clear failed: so does the receive
    if (t.status.error() != io::error::canceled)
      ++d.stats_.rx_errors;
    if (t.status.error() == io::error::not_connected)
      d.gone_ = true;
    a->finish(std::move(t.status));
    return;
  }
  ++d.stats_.halts;
  a->t_.buffer.clear();
  d.h_->submit(a->t_);
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::receive_awaiter::finish(io::result<std::size_t> r) noexcept {
  --d_->rx_ops_;
  if (!r && r.error() == io::error::canceled && !caller_.requested())
    r = std::unexpected(io::error::not_connected);
  result_ = std::move(r);
  waiter_.resume();
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline io::outcome<void> ecm_device<H, T, Slots>::try_transmit(vtr::lease l) {
  if (!ready_ || gone_)
    io::raise_packet_failure(lost_ || gone_ ? io::error::not_connected : io::error::closed);
  if (l.size() == 0 || l.size() > f_.max_segment)
    io::raise_packet_failure(io::error::invalid_argument);
  const bool zlp = l.size() % out_.max_packet == 0;
  const std::size_t need = zlp ? 2 : 1;
  if (Slots - busy_slots_ < need) {
    ++stats_.tx_full;
    return std::unexpected(io::error::no_buffer_space);
  }
  tx_slot& frame = reserve();
  tx_slot* zero = zlp ? &reserve() : nullptr;
  launch(frame, std::move(l));
  if (zero != nullptr) {
    ++stats_.tx_zero_length;
    launch(*zero, vtr::lease::borrow(std::span<std::byte>(zero->zero)));
  }
  ++stats_.tx_frames;
  return {};
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline auto ecm_device<H, T, Slots>::reserve() noexcept -> tx_slot& {
  for (auto& s : tx_) {
    if (s.in_use)
      continue;
    s.in_use = true;
    ++busy_slots_;
    s.torn = false;
    s.cancel.reset();
    s.deadline.emplace(*timers_, s.cancel, timers_->now() + tx_limit);
    return s;
  }
  VTR_ASSERT(false); // unreachable: try_transmit counted the free slots
  return tx_.front();
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::launch(tx_slot& s, vtr::lease l) noexcept {
  s.p = &out_;
  s.buffer = std::move(l);
  s.token = s.cancel.token();
  s.on_complete = &sent;
  h_->submit(s);
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::sent(transfer& t) noexcept {
  auto& s = static_cast<tx_slot&>(t);
  ecm_device& d = *s.owner;
  s.deadline.reset();
  if (!t.status && t.status.error() == io::error::canceled) {
    // Its deadline (the function did not take it in tx_limit), or detach().
    if (!s.torn)
      ++d.stats_.tx_timeouts;
  } else if (!t.status) {
    ++d.stats_.tx_errors;
    if (t.status.error() == io::error::not_connected)
      d.gone_ = true;
    if (t.status.error() == io::error::unsupported && !d.out_clearing_ && d.ready_) {
      // The bulk OUT endpoint is halted: no packet of this send moved, so DATA0 is next
      // for every send from here on; and CLEAR_FEATURE(ENDPOINT_HALT).
      d.out_clearing_ = true;
      d.out_.toggle = false;
      d.clear_out_.owner = &d;
      d.clear_out_.p = &d.dev_->ep0;
      d.clear_out_.setup = clear_halt(d.f_.bulk_out.address);
      d.clear_out_.buffer = vtr::lease{};
      d.clear_out_.token = d.detach_.token();
      d.clear_out_.on_complete = &out_cleared;
      d.h_->submit(d.clear_out_);
    }
  }
  t.buffer.reset(); // the terminal completion: the lease goes back, the slot is free
  s.in_use = false;
  --d.busy_slots_;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::out_cleared(transfer& t) noexcept {
  auto& d = *static_cast<tx_slot&>(t).owner;
  d.out_clearing_ = false;
  if (t.status)
    ++d.stats_.halts;
  else if (t.status.error() == io::error::not_connected)
    d.gone_ = true;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline bool ecm_device<H, T, Slots>::take(transfer& t) noexcept {
  if (!t.status) {
    if (t.status.error() != io::error::canceled)
      ++stats_.rx_errors;
    if (t.status.error() == io::error::not_connected)
      gone_ = true;
    return true;
  }
  const std::size_t n = *t.status;
  if (discarding_) { // inside an over-long frame: up to its short packet
    ++stats_.rx_discarded;
    discarding_ = n == t.requested;
    if (discarding_ && ++discard_run_ >= discard_limit) {
      discard_run_ = 0; // this receive gives up; the next one goes on discarding
      ++stats_.rx_errors;
      t.status = std::unexpected(io::error::message_too_long);
      return true;
    }
    return false;
  }
  if (n == t.requested || n > f_.max_segment) {
    ++stats_.rx_too_long;
    ++stats_.rx_discarded;
    discarding_ = n == t.requested;
    discard_run_ = 1;
    return false;
  }
  if (n == 0) {
    ++stats_.rx_empty;
    return false;
  }
  if (n < ethernet_header) {
    ++stats_.rx_runts;
    return false;
  }
  ++stats_.rx_frames;
  return true;
}

template <host_controller H, io::timer_service T, std::size_t Slots>
inline void ecm_device<H, T, Slots>::set_link(bool up) noexcept {
  if (up == link_up_)
    return;
  ++stats_.link_changes;
  link_up_ = up;
  if (link_up_ == reported_)
    bounced_ = true; // back where link_changed() last left it: the outage still reported
}

} // namespace vtr::usb::cdc
