// The bodies of lan95xx::device's member functions (vtr/lan95xx/lan95xx.hpp, which
// declares them with their contracts). Part of lan95xx.hpp, which includes it at its end;
// included first, it includes lan95xx.hpp, which then finishes this file's definitions.
#pragma once

#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/lan95xx/lan95xx.hpp> // IWYU pragma: keep

namespace vtr::lan95xx {

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::start(usb::device& d, const function& f,
                                                  vtr::lease scratch, io::cancel_token stop,
                                                  std::optional<io::mac_address> mac) {
  if (scratch.capacity() < 64 || !usable(f) || !idle())
    co_return std::unexpected(io::error::invalid_argument);
  if (mac)
    use_address(*mac);
  ready_ = disconnected_ = discarding_ = phy_pending_ = false;
  stop_src_.reset();
  dev_ = &d;
  f_ = f;
  scratch_ = std::move(scratch);
  {
    auto c = co_await usb::control(*h_, *timers_, d.ep0, usb::set_configuration(f.configuration),
                                   register_buffer(), stop);
    if (!c.status)
      co_return std::unexpected(c.status.error());
  }
  if (auto r = co_await reset_until_clear(reg::hw_cfg, bits::hw_cfg_lrst, stop); !r)
    co_return r;
  if (auto r = co_await reset_until_clear(reg::pm_ctrl, bits::pm_ctrl_phy_rst, stop); !r)
    co_return r;
  // The address.
  if (!given_ && !started_) {
    auto lo = co_await read(reg::addrl, stop);
    if (!lo)
      co_return std::unexpected(lo.error());
    auto hi = co_await read(reg::addrh, stop);
    if (!hi)
      co_return std::unexpected(hi.error());
    for (int i = 0; i < 4; ++i)
      mac_.bytes[i] = static_cast<std::uint8_t>(*lo >> (8 * i));
    mac_.bytes[4] = static_cast<std::uint8_t>(*hi);
    mac_.bytes[5] = static_cast<std::uint8_t>(*hi >> 8);
  }
  bool zero = true;
  for (auto b : mac_.bytes)
    zero &= b == 0;
  if (zero || (mac_.bytes[0] & 1))
    co_return std::unexpected(io::error::invalid_argument);
  const std::uint32_t addrl = std::uint32_t{mac_.bytes[0]} | std::uint32_t{mac_.bytes[1]} << 8 |
                              std::uint32_t{mac_.bytes[2]} << 16 |
                              std::uint32_t{mac_.bytes[3]} << 24;
  const std::uint32_t addrh = std::uint32_t{mac_.bytes[4]} | std::uint32_t{mac_.bytes[5]} << 8;
  if (auto r = co_await write(reg::addrl, addrl, stop); !r)
    co_return r;
  if (auto r = co_await write(reg::addrh, addrh, stop); !r)
    co_return r;
  // One frame per transfer; NAK an empty bulk IN.
  auto hw = co_await read(reg::hw_cfg, stop);
  if (!hw)
    co_return std::unexpected(hw.error());
  const std::uint32_t hw_cfg = (*hw | bits::hw_cfg_bir) & ~(bits::hw_cfg_mef | bits::hw_cfg_bce);
  using setting = std::pair<std::uint16_t, std::uint32_t>; // a register and its value
  for (auto [r, v] :
       {setting{reg::hw_cfg, hw_cfg}, setting{reg::burst_cap, 0u}, setting{reg::rx_cfg, 0u},
        setting{reg::int_sts, 0xffffffffu}, setting{reg::flow, 0u},
        setting{reg::afc_cfg, bits::afc_default}, setting{reg::coe_cr, 0u}})
    if (auto w = co_await write(r, v, stop); !w)
      co_return w;
  id_ = 0;
  if (auto id = co_await read(reg::id_rev, stop); id)
    id_ = *id;
  else
    co_return std::unexpected(id.error());
  // The PHY.
  if (auto r = co_await mdio_write(phy::bmcr, phy::bmcr_reset, stop); !r)
    co_return r;
  bool reset_done = false;
  for (int i = 0; i < reset_polls && !reset_done; ++i) {
    co_await io::pause_until(*timers_, timers_->now() + reset_poll, stop);
    auto v = co_await mdio_read(phy::bmcr, stop);
    if (!v)
      co_return std::unexpected(v.error());
    reset_done = (*v & phy::bmcr_reset) == 0;
  }
  if (!reset_done)
    co_return std::unexpected(io::error::timed_out);
  if (auto r = co_await mdio_write(phy::advertise, phy::adv_all, stop); !r)
    co_return r;
  if (auto v = co_await mdio_read(phy::int_src, stop); !v)
    co_return std::unexpected(v.error());
  if (auto r = co_await mdio_write(phy::int_mask, phy::int_link_down | phy::int_anegcomplete, stop);
      !r)
    co_return r;
  if (auto r = co_await mdio_write(phy::bmcr, phy::bmcr_anenable | phy::bmcr_anrestart, stop); !r)
    co_return r;
  // The MAC on.
  auto cr = co_await read(reg::mac_cr, stop);
  if (!cr)
    co_return std::unexpected(cr.error());
  mac_cr_ = (*cr & ~(bits::mac_cr_prms | bits::mac_cr_rxall)) | bits::mac_cr_mcpas |
            bits::mac_cr_txen | bits::mac_cr_rxen;
  for (auto [r, v] : {setting{reg::mac_cr, mac_cr_}, setting{reg::tx_cfg, bits::tx_cfg_on},
                      setting{reg::int_ep_ctl, bits::int_ep_phy}})
    if (auto w = co_await write(r, v, stop); !w)
      co_return w;
  in_ = usb::endpoint_pipe(d.address, f.bulk_in, d.speed);
  out_ = usb::endpoint_pipe(d.address, f.bulk_out, d.speed);
  notify_ = usb::endpoint_pipe(d.address, f.notify, d.speed);
  if (auto r = co_await update_link(stop); !r)
    co_return r;
  ready_ = true;
  if (!started_) {
    reported_ = link_up_; // the state at the first start is not a change
    bounced_ = false;
    stats_.link_changes = 0;
  }
  started_ = true;
  lost_ = false;
  co_return io::result<void>{};
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::detach(io::cancel_token stop, time::duration limit) {
  if (!started_)
    co_return io::result<void>{};
  if (!lost_) {
    lost_ = true;
    ++stats_.detaches;
    set_link(false);
  }
  this->stop();
  const time::instant give_up = timers_->now() + limit;
  while (!idle()) {
    if (timers_->now() >= give_up)
      co_return std::unexpected(io::error::timed_out);
    if (auto r = co_await timers_->sleep_until(timers_->now() + detach_poll, stop); !r)
      co_return std::unexpected(r.error());
  }
  co_return io::result<void>{};
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::stop() noexcept {
  ready_ = false;
  if (!started_)
    lost_ = false;
  stop_src_.request_cancel(); // receives, the notification read, the OUT endpoint's clear
  for (auto& s : tx_) {
    if (s.in_use && !s.cancel.requested()) {
      s.torn = true;
      s.cancel.request_cancel();
    }
  }
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
io::packet_capabilities device<H, T, Slots>::capabilities() const noexcept {
  io::packet_capabilities c;
  c.mtu = max_frame - ethernet_header;
  return c;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
std::uint32_t device<H, T, Slots>::receive_room() const noexcept {
  const std::uint32_t mps = in_.max_packet == 0 ? 1 : in_.max_packet;
  const std::uint32_t most = rx_status_bytes + max_frame + fcs_bytes + 3;
  return (most + mps - 1) / mps * mps + mps;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
std::optional<bool> device<H, T, Slots>::link_changed() noexcept {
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

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<void> device<H, T, Slots>::run(io::cancel_token stop) {
  while (!stop.requested()) {
    if (ready_) {
      ++run_ops_;
      detail::either_cancel cancel(stop, stop_src_.token());
      const io::cancel_token t = cancel.token();
      auto c = co_await usb::submit(*h_, notify_, notify_buf_.borrow(), t);
      const bool halted = take_notification(c);
      try {
        // A PHY interrupt whose handling failed is handled again every period, whether
        // the device reports it again or not (it may not: the report is of a change).
        if (phy_pending_ && !t.requested())
          co_await handle_phy(t);
        if (halted && !t.requested())
          co_await clear_notify_halt(t);
      } catch (const vtr::out_of_space&) { // still pending, or halted: again in a period
        ++stats_.no_memory;
      }
      --run_ops_;
    }
    // Every pass waits the period: an endpoint that fails at once is not a spin.
    co_await io::pause_until(*timers_, timers_->now() + notify_period, stop);
  }
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
bool device<H, T, Slots>::take_notification(const io::completion<std::size_t>& c) noexcept {
  if (c.status) {
    const auto b = c.buffer.bytes();
    std::uint32_t sts = 0;
    if (b.size() < 4)
      ++stats_.notify_errors;
    else
      for (int i = 0; i < 4; ++i)
        sts |= std::to_integer<std::uint32_t>(b[i]) << (8 * i);
    phy_pending_ |= (sts & bits::int_sts_phy) != 0;
    return false;
  }
  const io::error e = c.status.error();
  if (e == io::error::not_connected)
    lose(); // which cancels run()'s token, as every transfer's
  else if (e != io::error::timed_out && e != io::error::canceled && e != io::error::closed)
    ++stats_.notify_errors;
  return e == io::error::unsupported;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<void> device<H, T, Slots>::handle_phy(io::cancel_token t) {
  // The source first (reading it clears it), then the link, then INT_STS.
  const auto src = co_await mdio_read(phy::int_src, t);
  bool ok = src.has_value();
  if (ok) {
    const auto link = co_await update_link(t);
    ok = link.has_value();
  }
  if (ok) {
    const auto cleared = co_await write(reg::int_sts, bits::int_sts_phy, t);
    ok = cleared.has_value();
  }
  if (ok)
    phy_pending_ = false;
  else if (!t.requested())
    ++stats_.register_errors;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<void> device<H, T, Slots>::clear_notify_halt(io::cancel_token t) { // 9.4.5
  notify_.toggle = false;
  auto r = co_await usb::control(*h_, *timers_, dev_->ep0, usb::clear_halt(f_.notify.address),
                                 vtr::lease{}, t);
  if (r.status)
    ++stats_.halts;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
device<H, T, Slots>::receive_awaiter::receive_awaiter(device* d, vtr::lease l,
                                                      io::cancel_token t) noexcept
    : d_(d), caller_(t), link_(t) {
  t_.self = this;
  stop_reg_.self = this;
  t_.p = &d->in_;
  t_.buffer = std::move(l);
  t_.token = link_.token();
  t_.on_complete = &done;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
bool device<H, T, Slots>::receive_awaiter::await_ready() noexcept {
  if (caller_.requested()) {
    result_ = std::unexpected(io::error::canceled);
    return true;
  }
  if (!d_->ready_) { // gone or detached: not_connected, so a receive loop retries
    result_ = std::unexpected(d_->down() ? io::error::not_connected : io::error::closed);
    return true;
  }
  if (t_.buffer.empty() || t_.buffer.capacity() < d_->receive_room()) {
    result_ = std::unexpected(io::error::invalid_argument);
    return true;
  }
  t_.buffer.clear();
  return false;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  waiter_.set(h);
  ++d_->receives_;
  d_->stop_src_.token().register_callback(stop_reg_, &on_stop);
  d_->h_->submit(t_);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
io::completion<std::size_t> device<H, T, Slots>::receive_awaiter::await_resume() {
  if (!result_ && result_.error() == io::error::unsupported)
    vtr::raise<vtr::io_failure>(io::error::unsupported);
  return io::packet_received({std::move(result_), std::move(t_.buffer)});
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::receive_awaiter::complete(io::result<std::size_t> r) noexcept {
  stop_reg_.unregister();
  --d_->receives_;
  if (!r && r.error() == io::error::canceled && !caller_.requested() && d_->down())
    r = std::unexpected(io::error::not_connected);
  result_ = std::move(r);
  waiter_.resume();
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::receive_awaiter::done(usb::transfer& t) noexcept {
  auto* a = static_cast<node&>(t).self;
  device& d = *a->d_;
  if (!t.status && t.status.error() == io::error::unsupported && !a->cleared_ &&
      !t.token.requested()) {
    // The bulk IN endpoint is halted: DATA0 next, and CLEAR_FEATURE(ENDPOINT_HALT).
    a->cleared_ = true;
    d.in_.toggle = false;
    a->c_.self = a;
    a->c_.p = &d.dev_->ep0;
    a->c_.setup = usb::clear_halt(d.f_.bulk_in.address);
    a->c_.buffer = vtr::lease{};
    a->c_.token = a->link_.token();
    a->c_.on_complete = &cleared;
    d.h_->submit(a->c_);
    return;
  }
  if (!t.status && t.status.error() == io::error::not_connected)
    d.lose();
  if (d.take(t)) {
    a->complete(std::move(t.status));
  } else if (!d.ready_ || t.token.requested()) { // stopped while a frame was dropped
    t.buffer.clear();
    a->complete(std::unexpected(t.token.requested() ? io::error::canceled
                                : d.down()          ? io::error::not_connected
                                                    : io::error::closed));
  } else {
    t.buffer.clear();
    d.h_->submit(t); // dropped: the next transfer
  }
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::receive_awaiter::cleared(usb::transfer& t) noexcept {
  auto* a = static_cast<node&>(t).self;
  device& d = *a->d_;
  if (!t.status) { // the clear failed: so does the receive
    if (t.status.error() == io::error::not_connected)
      d.lose();
    else if (t.status.error() != io::error::canceled)
      ++d.stats_.rx_errors;
    a->complete(std::move(t.status));
    return;
  }
  ++d.stats_.halts;
  a->t_.buffer.clear();
  d.h_->submit(a->t_);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
io::outcome<void> device<H, T, Slots>::try_transmit(vtr::lease l) {
  if (!ready_)
    io::raise_packet_failure(down() ? io::error::not_connected : io::error::closed);
  const std::uint32_t n = l.size();
  if (!io::frame_fits(capabilities().mtu, l.bytes()))
    io::raise_packet_failure(io::error::invalid_argument);
  const std::uint32_t total = n + tx_command_bytes;
  const bool zlp = total % out_.max_packet == 0;
  if (l.headroom() < tx_command_bytes) {
    if (l.capacity() < total) // no room for the command words
      io::raise_packet_failure(io::error::invalid_argument);
    std::byte* base = l.storage();
    std::memmove(base + tx_command_bytes, l.bytes().data(), n);
    l.set_region(tx_command_bytes, n);
  }
  const std::size_t need = zlp ? 2 : 1;
  if (Slots - busy_slots_ < need) {
    ++stats_.tx_full;
    return std::unexpected(io::error::no_buffer_space);
  }
  std::byte* h = l.prepend(tx_command_bytes).data();
  const std::uint32_t a = n | bits::tx_cmd_a_first | bits::tx_cmd_a_last;
  for (int i = 0; i < 4; ++i) {
    h[i] = static_cast<std::byte>(a >> (8 * i));
    h[4 + i] = static_cast<std::byte>(n >> (8 * i));
  }
  tx_slot& frame = reserve();
  tx_slot* zero = zlp ? &reserve() : nullptr;
  frame.end = zero;
  if (zero != nullptr)
    zero->frame = &frame;
  launch(frame, std::move(l));
  if (zero != nullptr) {
    ++stats_.tx_zero_length;
    launch(*zero, vtr::lease::borrow(std::span<std::byte>(zero->zero)));
  }
  ++stats_.tx_frames;
  return {};
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
auto device<H, T, Slots>::reserve() noexcept -> tx_slot& {
  for (auto& s : tx_) {
    if (s.in_use)
      continue;
    s.in_use = true;
    ++busy_slots_;
    s.torn = s.due = false;
    s.cancel.reset();
    s.deadline.emplace(*timers_, s.cancel, timers_->now() + tx_limit);
    return s;
  }
  VTR_ASSERT(false); // unreachable: try_transmit counted the free slots
  return tx_.front();
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::launch(tx_slot& s, vtr::lease buffer) noexcept {
  s.p = &out_;
  s.buffer = std::move(buffer);
  s.token = s.cancel.token();
  s.on_complete = &sent;
  h_->submit(s);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::sent(usb::transfer& t) noexcept {
  auto& slot = static_cast<tx_slot&>(t);
  device& nic = *slot.owner;
  slot.deadline.reset();
  tx_slot* const end = std::exchange(slot.end, nullptr);
  if (end != nullptr)
    end->frame = nullptr;
  if (tx_slot* const frame = std::exchange(slot.frame, nullptr); frame != nullptr)
    frame->end = nullptr; // a zero-length packet that ended before its frame
  if (!t.status) {
    nic.send_failed(slot, end);
  } else if (*t.status != 0 && *t.status % nic.out_.max_packet == 0) {
    if (end != nullptr)
      end->due = true;
    else if (nic.ready_)
      nic.cut(); // nothing is left to end this frame
  }
  t.buffer.reset(); // the terminal completion: the lease goes back, the slot is free
  slot.in_use = false;
  --nic.busy_slots_;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::send_failed(const tx_slot& failed, tx_slot* end) noexcept {
  const io::error e = failed.status.error();
  if (end != nullptr) { // no frame for it to end
    end->torn = true;
    end->cancel.request_cancel();
  }
  if (e == io::error::canceled) {
    // Its deadline (the device did not take it in tx_limit), or stop().
    if (!failed.torn)
      ++stats_.tx_timeouts;
  } else {
    ++stats_.tx_errors;
  }
  if (e == io::error::not_connected) {
    lose();
  } else if (ready_ && (failed.due || !failed.untouched)) {
    cut();
  } else if (e == io::error::unsupported && !out_clearing_ && ready_) {
    // The bulk OUT endpoint is halted, between two frames: DATA0 is next for every send
    // from here on; and CLEAR_FEATURE(ENDPOINT_HALT).
    out_clearing_ = true;
    out_.toggle = false;
    clear_out_.owner = this;
    clear_out_.p = &dev_->ep0;
    clear_out_.setup = usb::clear_halt(f_.bulk_out.address);
    clear_out_.buffer = vtr::lease{};
    clear_out_.token = stop_src_.token();
    clear_out_.on_complete = &out_cleared;
    h_->submit(clear_out_);
  }
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::out_cleared(usb::transfer& t) noexcept {
  auto& d = *static_cast<tx_slot&>(t).owner;
  d.out_clearing_ = false;
  if (t.status)
    ++d.stats_.halts;
  else if (t.status.error() == io::error::not_connected)
    d.lose();
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::lose() noexcept {
  if (disconnected_)
    return;
  disconnected_ = true;
  ++stats_.disconnects;
  stop();
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::cut() noexcept {
  disconnected_ = true;
  ++stats_.tx_cut;
  stop();
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
void device<H, T, Slots>::set_link(bool up) noexcept {
  if (up == link_up_)
    return;
  ++stats_.link_changes;
  link_up_ = up;
  if (link_up_ == reported_)
    bounced_ = true; // back where link_changed() last left it: the outage still reported
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
bool device<H, T, Slots>::take(usb::transfer& t) noexcept {
  if (!t.status) {
    if (t.status.error() != io::error::canceled)
      ++stats_.rx_errors;
    discarding_ |= t.buffer.size() != 0; // ended inside a frame: its rest comes next
    return true;
  }
  const std::size_t n = *t.status;
  if (discarding_) { // inside an over-long transfer or a cut frame: up to its short packet
    discarding_ = n == t.requested;
    return false;
  }
  if (n == t.requested) {
    ++stats_.rx_too_long;
    discarding_ = true;
    return false;
  }
  if (n < rx_status_bytes + ethernet_header + fcs_bytes) {
    ++stats_.rx_runts;
    return false;
  }
  const auto b = t.buffer.bytes();
  std::uint32_t status = 0;
  for (int i = 0; i < 4; ++i)
    status |= std::to_integer<std::uint32_t>(b[i]) << (8 * i);
  const auto len = rx_frame_length(status, n - rx_status_bytes);
  if (!len) {
    ++stats_.rx_bad;
    return false;
  }
  const std::size_t used = rx_status_bytes + *len + fcs_bytes;
  if (n > (used + 3) / 4 * 4)
    ++stats_.rx_trailing; // more than padding: another frame, which MEF off rules out
  t.buffer.trim_front(rx_status_bytes);
  t.buffer.trim_back(static_cast<std::uint32_t>(t.buffer.size() - *len));
  t.status = std::size_t{*len};
  ++stats_.rx_frames;
  return true;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<std::uint32_t>> device<H, T, Slots>::read(std::uint16_t r, io::cancel_token stop) {
  const usb::setup_packet s{usb::request_type::in | usb::request_type::vendor, request_read, 0, r,
                            4};
  auto c = co_await usb::control(*h_, *timers_, dev_->ep0, s, register_buffer(), stop);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  if (c.buffer.size() < 4)
    co_return std::unexpected(io::error::io_failure);
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i)
    v |= std::to_integer<std::uint32_t>(c.buffer.bytes()[i]) << (8 * i);
  co_return v;
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::write(std::uint16_t r, std::uint32_t v,
                                                  io::cancel_token stop) {
  vtr::lease data = register_buffer();
  std::byte* p = data.append(4).data();
  for (int i = 0; i < 4; ++i)
    p[i] = static_cast<std::byte>(v >> (8 * i));
  const usb::setup_packet s{usb::request_type::vendor, request_write, 0, r, 4};
  auto c = co_await usb::control(*h_, *timers_, dev_->ep0, s, std::move(data), stop);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  co_return io::result<void>{};
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::reset_until_clear(std::uint16_t r, std::uint32_t bit,
                                                              io::cancel_token stop) {
  auto v = co_await read(r, stop);
  if (!v)
    co_return std::unexpected(v.error());
  if (auto w = co_await write(r, *v | bit, stop); !w)
    co_return w;
  for (int i = 0; i < reset_polls; ++i) {
    co_await io::pause_until(*timers_, timers_->now() + reset_poll, stop);
    v = co_await read(r, stop);
    if (!v)
      co_return std::unexpected(v.error());
    if ((*v & bit) == 0)
      co_return io::result<void>{};
  }
  co_return std::unexpected(io::error::timed_out);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::mii_wait(io::cancel_token stop) {
  for (int i = 0; i < mii_polls; ++i) {
    auto v = co_await read(reg::mii_addr, stop);
    if (!v)
      co_return std::unexpected(v.error());
    if ((*v & bits::mii_busy) == 0)
      co_return io::result<void>{};
  }
  co_return std::unexpected(io::error::timed_out);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<std::uint16_t>> device<H, T, Slots>::mdio_read(std::uint8_t index,
                                                               io::cancel_token stop) {
  if (auto r = co_await mii_wait(stop); !r)
    co_return std::unexpected(r.error());
  if (auto r = co_await write(reg::mii_addr, mii_command(index, false), stop); !r)
    co_return std::unexpected(r.error());
  if (auto r = co_await mii_wait(stop); !r)
    co_return std::unexpected(r.error());
  auto v = co_await read(reg::mii_data, stop);
  if (!v)
    co_return std::unexpected(v.error());
  co_return static_cast<std::uint16_t>(*v);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::mdio_write(std::uint8_t index, std::uint16_t value,
                                                       io::cancel_token stop) {
  if (auto r = co_await mii_wait(stop); !r)
    co_return r;
  if (auto r = co_await write(reg::mii_data, value, stop); !r)
    co_return r;
  if (auto r = co_await write(reg::mii_addr, mii_command(index, true), stop); !r)
    co_return r;
  co_return co_await mii_wait(stop);
}

template <usb::host_controller H, io::timer_service T, std::size_t Slots>
task<io::result<void>> device<H, T, Slots>::update_link(io::cancel_token stop) {
  auto s = co_await mdio_read(phy::bmsr, stop);
  if (s)
    s = co_await mdio_read(phy::bmsr, stop);
  if (!s)
    co_return std::unexpected(s.error());
  const bool up = (*s & phy::bmsr_link) != 0;
  if (up) {
    auto adv = co_await mdio_read(phy::advertise, stop);
    if (!adv)
      co_return std::unexpected(adv.error());
    auto lpa = co_await mdio_read(phy::lpa, stop);
    if (!lpa)
      co_return std::unexpected(lpa.error());
    const std::uint32_t cr = lan95xx::full_duplex(*adv, *lpa) ? mac_cr_ | bits::mac_cr_fdpx
                                                              : mac_cr_ & ~bits::mac_cr_fdpx;
    if (cr != mac_cr_) {
      if (auto w = co_await write(reg::mac_cr, cr, stop); !w)
        co_return w;
      mac_cr_ = cr;
    }
  }
  set_link(up);
  co_return io::result<void>{};
}

} // namespace vtr::lan95xx
