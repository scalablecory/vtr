// The bodies of usb::hub_watcher's member functions. Their declarations and contracts are
// in `../hub_watch.hpp`, which includes this file at its end; included first, it includes
// hub_watch.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/usb/hub_watch.hpp>

namespace vtr::usb {

template <class Hub, hub_sink Sink>
task<io::error> hub_watcher<Hub, Sink>::run(io::cancel_token stop) {
  if (!hub_->ready())
    co_return io::error::closed;
  const io::error end = co_await watch(stop);
  if (end == io::error::canceled)
    co_return end;
  for (;;) { // each port in every pass, so that one that is refused holds up no other
    for (std::uint8_t port = 1; port <= hub_max_ports; ++port) {
      if ((seen_ >> port & 1) == 0)
        continue;
      try {
        task<void> gone = lose(port);
        co_await std::move(gone);
      } catch (const vtr::out_of_space&) { // still in seen_ if the sink was not told
        ++stats_.no_memory;
      }
    }
    if (seen_ == 0 || stop.requested())
      co_return end;
    co_await io::pause_until(hub_->timers(), hub_->timers().now() + hub_poll_period, stop);
  }
}

template <class Hub, hub_sink Sink>
task<io::error> hub_watcher<Hub, Sink>::watch(io::cancel_token stop) {
  pending_ = every_port();
  failed_reads_ = failed_looks_ = 0;
  polling_ = false;
  change_address_ = 0; // the hub may have been started on another device
  period_ = hub_poll_period;
  while (!stop.requested()) {
    bool again = true;
    io::result<void> r{};
    try {
      r = co_await handle_pending(stop);
      again = polling_ || pending_ != 0;
      if (r && !again && !stop.requested())
        r = co_await read_changes(stop);
    } catch (const vtr::out_of_space&) { // a frame was refused: what is pending still is
      ++stats_.no_memory;
    }
    if (!r)
      co_return r.error();
    if (stop.requested())
      break;
    if (polling_ && again)
      pending_ |= every_port();
    const auto wait = again ? hub_poll_period : period_;
    co_await io::pause_until(hub_->timers(), hub_->timers().now() + wait, stop);
  }
  co_return io::error::canceled;
}

template <class Hub, hub_sink Sink>
task<io::result<void>> hub_watcher<Hub, Sink>::read_changes(io::cancel_token stop) {
  vtr::lease buf = hub_->acquire();
  if (buf.empty())
    co_return io::result<void>{}; // the next pass asks again
  if (change_address_ == 0) {
    device& d = hub_->dev();
    // In a frame of its own, as is each step of the watch below that is not one of every read:
    // awaited where it is called it would be part of run()'s, which is there all the time.
    auto first = read_configuration(hub_->host(), hub_->timers(), d, 0, buf, stop);
    const auto r = co_await std::move(first);
    if (!r)
      co_return read_failed(r.error());
    const auto e = find_change_endpoint(buf.bytes());
    if (!e) {
      polling_ = true;
      co_return io::result<void>{};
    }
    changes_ = endpoint_pipe(d.address, *e, d.speed);
    change_address_ = e->address;
    period_ = interrupt_period(d.speed, e->interval);
    buf.clear();
  }
  // One packet per read: a report that fills its packet would otherwise not end the
  // transfer. The pool's buffer goes back whole (its release takes no size).
  const vtr::lease::raw whole = buf.detach();
  read_type read(wake_, stop);
  auto c = co_await submit(hub_->host(), changes_,
                           vtr::lease(whole.storage, changes_.max_packet, whole.release, whole.ctx),
                           read.token());
  if (c.status) {
    failed_reads_ = 0;
    ++stats_.reports;
    const auto bits = parse_hub_changes(c.buffer.bytes(), hub_->ports());
    stats_.bad_reports += !bits;
    pending_ |= bits ? *bits : every_port();
    co_return io::result<void>{};
  }
  const io::error e = c.status.error();
  if constexpr (looks_wished<Sink>)
    if (e == io::error::canceled && !stop.requested())
      co_return io::result<void>{}; // by look_at()
  if (e == io::error::timed_out) {  // a NAK: nothing changed
    failed_reads_ = 0;
    co_return io::result<void>{};
  }
  if (e == io::error::unsupported) { // halted (9.4.5)
    c.buffer.reset();
    changes_.toggle = false;
    auto clear = control(hub_->host(), hub_->timers(), hub_->dev().ep0, clear_halt(change_address_),
                         vtr::lease{}, stop);
    const auto cleared = co_await std::move(clear);
    stats_.halts += cleared.status.has_value();
  }
  co_return read_failed(e);
}

template <class Hub, hub_sink Sink>
io::result<void> hub_watcher<Hub, Sink>::read_failed(io::error e) noexcept {
  if (ends(e))
    return std::unexpected(e);
  if (e == io::error::no_buffer_space) // the controller's own: asked again
    return {};
  ++stats_.read_errors;
  polling_ = ++failed_reads_ >= hub_read_tries;
  return {};
}

template <class Hub, hub_sink Sink>
task<io::result<void>> hub_watcher<Hub, Sink>::handle_pending(io::cancel_token stop) {
  std::uint16_t failed = 0;
  for (std::uint8_t i = 0; i <= hub_->ports(); ++i) {
    const auto bit = static_cast<std::uint16_t>(1u << i);
    if ((pending_ & bit) == 0)
      continue;
    io::result<void> r{};
    try {
      auto looked = i == 0 ? look_at_hub(stop) : look(i, stop);
      r = co_await std::move(looked);
    } catch (const vtr::out_of_space&) { // still pending, and the next ports are looked at
      ++stats_.no_memory;
      continue;
    }
    if (r) {
      pending_ &= static_cast<std::uint16_t>(~bit);
    } else if (ends(r.error())) {
      co_return r;
    } else if (r.error() != io::error::no_buffer_space) {
      ++stats_.port_errors;
      failed |= bit;
    }
  }
  if (failed == 0) {
    failed_looks_ = 0;
  } else if (++failed_looks_ == hub_port_tries) {
    failed_looks_ = 0;
    pending_ &= static_cast<std::uint16_t>(~failed);
  }
  co_return io::result<void>{};
}

template <class Hub, hub_sink Sink>
task<io::result<void>> hub_watcher<Hub, Sink>::look(std::uint8_t port, io::cancel_token stop) {
  auto now = co_await hub_->port_status(port, stop);
  if (!now)
    co_return std::unexpected(now.error());
  const auto bit = static_cast<std::uint16_t>(1u << port);
  // The loss before the change bits are cleared: a clear that fails leaves the port to be
  // looked at again, and it must not find a new device taken for the old one.
  const bool lost =
      now->connection_changed() || !now->connected() || ((taken_ & bit) != 0 && !now->enabled());
  if ((seen_ & bit) != 0 && lost) {
    task<void> gone = lose(port);
    co_await std::move(gone);
  }
  for (std::uint16_t change = 0; change < 5; ++change) // C_PORT_CONNECTION to C_PORT_RESET
    if (now->change >> change & 1)
      if (auto r = co_await hub_->port_feature(
              port, static_cast<std::uint16_t>(hub_feature::c_port_connection + change), false,
              stop);
          !r)
        co_return r;
  if (now->over_current_changed())
    ++stats_.over_currents;
  if (!now->powered() && !now->over_current())
    if (auto r = co_await hub_->port_feature(port, hub_feature::port_power, true, stop); !r)
      co_return r;
  if (!now->connected() && now->connection_changed()) {
    // Somebody may have plugged something in while the sink let go: the change that told so may be
    // among those that were cleared.
    now = co_await hub_->port_status(port, stop);
    if (!now)
      co_return std::unexpected(now.error());
  }
  if (!now->connected() || (seen_ & bit) != 0)
    co_return io::result<void>{};
  auto& timers = hub_->timers();
  if (auto r = co_await timers.sleep_until(timers.now() + attach_debounce, stop); !r)
    co_return std::unexpected(r.error());
  now = co_await hub_->port_status(port, stop);
  if (!now)
    co_return std::unexpected(now.error());
  if (!now->connected() || now->connection_changed())
    co_return io::result<void>{}; // the change is still set: the hub reports the port again
  const bool takes = co_await sink_->connected(port, stop);
  seen_ |= bit; // now, not before: a frame of the sink's that is refused leaves it to be told
  ++stats_.connects;
  if (takes) {
    taken_ |= bit;
  } else {
    ++stats_.refused;
    const auto off = co_await hub_->disable_port(port, stop);
    if constexpr (shares_bus<typename Hub::host_type>)
      if (off) // the sink may have given it an address
        hub_->forget(port);
  }
  co_return io::result<void>{};
}

template <class Hub, hub_sink Sink>
task<void> hub_watcher<Hub, Sink>::lose(std::uint8_t port) {
  const auto bit = static_cast<std::uint16_t>(1u << port);
  if (taken_ & bit)
    co_await sink_->disconnected(port);
  taken_ &= static_cast<std::uint16_t>(~bit); // once it is told, as in look()
  seen_ &= static_cast<std::uint16_t>(~bit);
  ++stats_.disconnects;
  if constexpr (shares_bus<typename Hub::host_type>)
    hub_->forget(port); // nothing of the sink's uses the device any more
  (void)co_await hub_->disable_port(port, {});
}

template <class Hub, hub_sink Sink>
task<io::result<void>> hub_watcher<Hub, Sink>::look_at_hub(io::cancel_token stop) {
  const auto now = co_await hub_->status(stop);
  if (!now)
    co_return std::unexpected(now.error());
  for (const std::uint16_t change :
       {hub_feature::c_hub_local_power, hub_feature::c_hub_over_current})
    if (now->change >> change & 1)
      if (auto r = co_await hub_->clear_change(change, stop); !r)
        co_return r;
  stats_.hub_changes += now->change != 0;
  stats_.over_currents += now->over_current_changed();
  if (now->over_current_changed() && !now->over_current())
    pending_ |= every_port(); // each unpowered port is powered again by its look
  co_return io::result<void>{};
}

} // namespace vtr::usb
