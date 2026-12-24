// The bodies of usb::root_watcher's member functions. Their declarations and contracts are in
// `../root_watch.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/root_watch.hpp>

namespace vtr::usb {

template <watched_controller H, io::timer_service T, port_sink Sink>
unsigned root_watcher<H, T, Sink>::ports() const noexcept {
  if constexpr (numbered_ports<H>)
    return bus_.controller().ports();
  else
    return 1;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
port_status root_watcher<H, T, Sink>::status(unsigned port) noexcept {
  if constexpr (numbered_ports<H>)
    return bus_.controller().port(port);
  else
    return bus_.controller().port();
}

template <watched_controller H, io::timer_service T, port_sink Sink>
void root_watcher<H, T, Sink>::tried_port::set_port_reset(bool on) {
  H& h = watcher->bus_.controller();
  if (on) {
    port_record& p = watcher->record(at->port);
    at->reset = true;
    watcher->bus_.give_back(p.address);
    p.address = 0;
  } else if (limited) {
    limit.emplace(*watcher->timers_, at->request.source(),
                  watcher->timers_->now() + root_first_limit);
  }
  if constexpr (numbered_ports<H>)
    h.set_port_reset(at->port, on);
  else
    h.set_port_reset(on);
}

template <watched_controller H, io::timer_service T, port_sink Sink>
bool root_watcher<H, T, Sink>::stays(unsigned port, std::uint8_t address) noexcept {
  const port_status s = status(port);
  if constexpr (requires(H& h) { h.has(address); }) {
    if (!bus_.controller().has(address))
      return false;
  }
  return s.connected && s.enabled;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
void root_watcher<H, T, Sink>::vacate(unsigned port) noexcept {
  port_record& p = record(port);
  bus_.give_back(p.address);
  p.address = 0;
  p.now = vacant;
  p.starved = p.told = 0;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
void root_watcher<H, T, Sink>::look() noexcept {
  const bool again = timers_->now() >= memory_due_;
  if (again)
    memory_due_ = time::instant::max();
  for (unsigned n = 1; n <= ports(); ++n) {
    port_record& p = record(n);
    if (again)
      p.starved = 0;
    const bool connected = status(n).connected;
    if (p.busy)
      p.left |= !connected;
    else if (p.now == up)
      p.now = stays(n, p.address) ? up : gone;
    else if (p.now == gone)
      continue;
    else if (!connected)
      vacate(n);
    else if (p.now == vacant)
      p.now = first;
  }
}

template <watched_controller H, io::timer_service T, port_sink Sink>
unsigned root_watcher<H, T, Sink>::find_due(state from, state to, unsigned port) const noexcept {
  for (; port <= ports(); ++port) {
    const port_record& p = ports_[port - 1];
    if (p.now >= from && p.now <= to && !p.busy && !p.starved)
      return port;
  }
  return 0;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
bool root_watcher<H, T, Sink>::news() const noexcept {
  return find_due(gone, gone) != 0 || find_due(first, first) != 0;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
bool root_watcher<H, T, Sink>::waited_for() const noexcept {
  for (const port_record& p : ports_)
    if (p.busy && p.now == first)
      return true;
  return false;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
bool root_watcher<H, T, Sink>::owes_news() noexcept {
  for (const port_record& p : ports_)
    if (p.now == up || p.now == gone)
      return true;
  return false;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
bool root_watcher<H, T, Sink>::starve(unsigned port) {
  port_record& p = record(port);
  if (p.now != gone && (p.now < first || p.now > second_last))
    return false;
  ++stats_.no_memory;
  p.starved = 1;
  if (memory_due_ == time::instant::max())
    memory_due_ = timers_->now() + root_memory_period;
  if (p.now != gone && !p.told) {
    p.told = 1;
    sink_->failed(at(port), io::error::no_buffer_space);
  }
  return true;
}

template <watched_controller H, io::timer_service T, port_sink Sink>
task<void> root_watcher<H, T, Sink>::run(vtr::lease& scratch, io::cancel_token stop) {
  VTR_ASSERT(scratch.capacity() >= scratch_bytes);
  while (!stop.requested()) {
    look();
    bool served = false, more = true;
    // What is gone comes first, so that a sink with room for one stick has let go of it when it
    // shows at another port. Then a first try for each port in turn, then one second try.
    for (unsigned passed = 0; more && !stop.requested();) {
      unsigned port = find_due(gone, gone);
      if (port == 0) {
        port = find_due(first, first, passed + 1);
        if (port != 0)
          passed = port;
      }
      if (port == 0) {
        port = find_due(second, second_last);
        if (port == 0)
          break;
        more = false;
        if (record(port).now != second_last && news()) {
          gives_way(port);
          continue;
        }
      }
      served = true;
      try {
        task<void> one = serve(port, scratch, stop);
        co_await std::move(one);
      } catch (const vtr::out_of_space&) {
        if (!starve(port)) // the sink's own
          throw;
      }
    }
    if (!bus_.controller().ready() && !owes_news())
      co_return;
    co_await io::pause_until(*timers_, timers_->now() + (served ? bus_poll : root_look_period),
                             stop);
  }
}

template <watched_controller H, io::timer_service T, port_sink Sink>
task<void> root_watcher<H, T, Sink>::serve(unsigned port, vtr::lease& scratch,
                                           io::cancel_token stop) {
  struct at_work {
    port_record* p;
    explicit at_work(port_record& r) noexcept : p(&r) { p->busy = 1, p->left = 0; }
    at_work(const at_work&) = delete;
    at_work& operator=(const at_work&) = delete;
    ~at_work() { p->busy = 0; }
  } working(record(port));
  step s(port, scratch, stop);
  s.gives_way = record(port).now >= second && record(port).now < second_last;
  if (record(port).now == gone)
    co_await when_all(tell_gone(s), look_beside(s));
  else
    co_await when_all(try_device(s), look_beside(s));
}

template <watched_controller H, io::timer_service T, port_sink Sink>
task<void> root_watcher<H, T, Sink>::look_beside(step& s) {
  while (co_await timers_->sleep_until(timers_->now() + root_look_period, s.over.token())) {
    look();
    if (s.gives_way && !s.gave_way && (news() || (s.reset && waited_for()))) {
      s.gave_way = true;
      s.request.source().request_cancel();
    }
  }
}

template <watched_controller H, io::timer_service T, port_sink Sink>
task<void> root_watcher<H, T, Sink>::tell_gone(step& s) {
  const ends done(s);
  task<void> told = sink_->disconnected(at(s.port));
  co_await std::move(told);
  vacate(s.port); // nothing uses its address any more
}

template <watched_controller H, io::timer_service T, port_sink Sink>
task<io::result<void>> root_watcher<H, T, Sink>::meet(step& s, vtr::lease& scratch,
                                                      device& found) {
  tried_port root{this, &s, record(s.port).now == first};
  auto named = enumerate_root(bus_, root, *timers_, 0, scratch, found, s.request.token(),
                              time::duration{});
  if (const auto r = co_await std::move(named); !r)
    co_return r;
  auto read = read_configuration(bus_, *timers_, found, 0, scratch, s.request.token());
  if (const auto r = co_await std::move(read); !r)
    co_return std::unexpected(r.error());
  co_return io::result<void>{};
}

template <watched_controller H, io::timer_service T, port_sink Sink>
task<void> root_watcher<H, T, Sink>::try_device(step& s) {
  const ends done(s);
  port_record& p = record(s.port);
  ++stats_.tries;
  device found;
  // The try gets the storage without its release: a lease that is passed to a coroutine whose
  // frame is refused is gone, and `scratch` has to last for the next try.
  const vtr::lease::raw whole = s.scratch->detach();
  vtr::lease part(whole.storage, whole.capacity, nullptr, nullptr);
  io::result<void> met{};
  bool refused = false;
  try {
    auto task_of = meet(s, part, found);
    met = co_await std::move(task_of);
  } catch (const vtr::out_of_space&) {
    refused = true;
    met = std::unexpected(io::error::no_buffer_space);
  }
  const std::uint32_t read = part.size();
  if (refused || part) // otherwise the controller keeps it, and has stopped
    *s.scratch = vtr::lease(whole.storage, whole.capacity, whole.release, whole.ctx);
  if (found.address != 0)
    p.address = found.address;
  if (s.stop.requested())
    co_return;
  if (!met) {
    try_failed(s, met.error());
  } else if (stays(s.port, p.address)) {
    p.now = up;
    p.told = 0;
    ++stats_.connects;
    s.scratch->commit(read);
    sink_->connected(at(s.port), found, s.scratch->bytes());
  } else {
    vacate(s.port);
  }
}

template <watched_controller H, io::timer_service T, port_sink Sink>
void root_watcher<H, T, Sink>::try_failed(step& s, io::error why) {
  port_record& p = record(s.port);
  if (p.left || !status(s.port).connected) {
    vacate(s.port);
  } else if (why == io::error::no_buffer_space) {
    (void)starve(s.port);
  } else if (why == io::error::canceled && s.gave_way) {
    gives_way(s.port);
  } else if (p.now == first && why != io::error::message_too_long) {
    p.now = second;
  } else {
    p.now = given_up;
    ++stats_.failures;
    sink_->failed(at(s.port), why == io::error::canceled ? io::error::timed_out : why);
  }
}

} // namespace vtr::usb
