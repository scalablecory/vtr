// The bodies of usb::sockets's member functions. Their declarations and contracts are in
// `../sockets.hpp`, which includes this file at its end.
#pragma once

#include <optional>
#include <utility>
#include <vtr/usb/sockets.hpp>

namespace vtr::usb {

namespace detail {
// How many looks pass before what waits for memory is tried again.
inline constexpr unsigned hungry_looks = 5;
} // namespace detail

template <watched_controller H, io::timer_service T, device_taker... Takers>
template <class F>
void sockets<H, T, Takers...>::each_spot(F&& act) {
  for (std::size_t n = 0; n < ports_.size(); ++n)
    if (ports_[n].address != 0)
      act(spot_of(place{0, static_cast<std::uint8_t>(n + 1)}));
  hubs_.for_each([&](hub_node& hub) {
    for (std::uint8_t port = 1; port <= hub_max_ports; ++port)
      if (hub.ports[port - 1].address != 0)
        act(hub.spot_of(port));
  });
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::check_begin() {
  if (over_ != nullptr)
    vtr::panic("usb::sockets: run() while it runs");
  if (ended_)
    vtr::panic("usb::sockets: run() after a stop: the hubs' devices are lost, make a new one");
  H& h = root_.bus().controller();
  const auto check = [](const port_status& s) {
    if (s.connected && s.enabled && s.speed != usb::speed::super)
      vtr::panic("usb::sockets: somebody else has enabled a port of this controller");
  };
  if constexpr (numbered_ports<H>) {
    for (unsigned n = 1; n <= h.ports(); ++n)
      check(h.port(n));
  } else {
    check(h.port());
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::keep(std::exception_ptr why) noexcept {
  if (!failure_)
    failure_ = std::move(why); // NOLINT(performance-move-const-arg): Microsoft's only copies
}

// ------------------------------------------------------------------------------ one device

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::met(spot s, const device& found,
                                   std::span<const std::byte> configuration) {
  *s.of = record{.address = found.address, .packet = found.ep0.max_packet, .speed = found.speed};
  offer(s, found, configuration);
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
template <std::size_t Index>
void sockets<H, T, Takers...>::offer_to(spot s, const device& found,
                                        std::span<const std::byte> configuration) {
  auto& taker = std::get<Index>(takers_);
  if constexpr (device_teller<std::remove_reference_t<decltype(taker)>>) {
    if (!s.of->told)
      taker.connected(s.at, found, configuration);
  } else if (s.of->has == nobody && taker.connected(s.at, found, configuration)) {
    s.of->has = Index + 1;
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::offer(spot s, const device& found,
                                     std::span<const std::byte> configuration) {
  try {
    [&]<std::size_t... Index>(std::index_sequence<Index...>) {
      (offer_to<Index>(s, found, configuration), ...);
    }(std::index_sequence_for<Takers...>{});
  } catch (...) {
    keep(std::current_exception());
    return;
  }
  s.of->told = 1;
  if (s.of->has == nobody && found.descriptor.device_class == class_hub)
    open_hub(s, found);
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::open_hub(spot s, const device& found) {
  if (found.speed == usb::speed::super || s.at.depth() == most_sockets) {
    s.of->has = hub_dead;
    tell_failed(s.at, io::error::unsupported);
    return;
  }
  s.of->has = hub_up;
  ++tasks_.running;
  bool begun = false;
  try {
    begun = start_detached(serve_hub(s, found), &tasks_, "usb::sockets, a hub");
  } catch (const vtr::out_of_space&) { // its frame was refused
  }
  if (!begun) {
    --tasks_.running;
    starve(s);
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::starve(spot s) {
  s.of->has = nobody;
  s.of->hungry = 1;
  if (!s.of->starved) {
    s.of->starved = 1;
    tell_failed(s.at, io::error::no_buffer_space);
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::tell_failed(socket at, io::error why) {
  const auto tell = [&](auto& taker) {
    if constexpr (requires { taker.failed(at, why); })
      taker.failed(at, why);
  };
  try {
    std::apply([&](auto&... taker) { (tell(taker), ...); }, takers_);
  } catch (...) {
    keep(std::current_exception());
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::tell_tellers_gone(socket at) {
  const auto tell = [&](auto& taker) {
    if constexpr (device_teller<std::remove_reference_t<decltype(taker)>> &&
                  requires { taker.disconnected(at); })
      taker.disconnected(at);
  };
  try {
    std::apply([&](auto&... taker) { (tell(taker), ...); }, takers_);
  } catch (...) {
    keep(std::current_exception());
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
template <std::size_t Index>
task<void> sockets<H, T, Takers...>::tell_taker_gone(std::uint8_t has, socket at) {
  if constexpr (Index < sizeof...(Takers)) {
    auto& taker = std::get<Index>(takers_);
    if constexpr (!device_teller<std::remove_reference_t<decltype(taker)>>)
      if (has == Index + 1)
        return taker.disconnected(at);
    return tell_taker_gone<Index + 1>(has, at);
  } else {
    return {};
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::part(spot s) {
  record& r = *s.of;
  if (r.busy)
    offer_stop_->source().request_cancel();
  while (r.busy)
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  if (r.has >= hub_up) {
    if (hub_node* hub = node_of(&r)) {
      hub->pulled = true;
      hub->stop.source().request_cancel();
    }
    while (node_of(&r) != nullptr)
      co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  } else if (task<void> gone = tell_taker_gone<0>(r.has, s.at); gone.valid()) {
    co_await std::move(gone);
    mark_offers();
  }
  const bool told = r.told != 0;
  r = record{};
  if (told)
    tell_tellers_gone(s.at);
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::offer_again(spot s) {
  record& kept = *s.of;
  io::linked_cancel_source request(over_->token());
  const at_work working(*this, kept, request); // however it ends
  const typename T::deadline limit(*timers_, request.source(), timers_->now() + root_first_limit);
  kept.hungry = kept.starved; // unless it is offered below
  vtr::lease scratch = buffers_.try_acquire();
  if (scratch.empty()) {
    kept.hungry = 1;
    co_return;
  }
  device found;
  found.address = kept.address;
  found.speed = kept.speed;
  found.ep0 = control_pipe(kept.address, kept.packet, kept.speed);
  scratch.clear();
  auto c = co_await control(root_.bus(), *timers_, found.ep0,
                            get_descriptor(descriptor::device, 0, device_descriptor_size),
                            std::move(scratch), request.token());
  if (!c.status)
    co_return;
  const auto parsed = parse_device_descriptor(c.buffer.bytes());
  if (!parsed)
    co_return;
  found.descriptor = *parsed;
  const auto read =
      co_await read_configuration(root_.bus(), *timers_, found, 0, c.buffer, request.token());
  if (!read || request.token().requested())
    co_return;
  kept.hungry = 0;
  offer(s, found, c.buffer.bytes());
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::renew(spot s)
  requires(reset_wisher<Takers> || ...)
{
  if (s.at.depth() == 1) {
    root_.meet_again(static_cast<unsigned>(s.of - ports_.data()) + 1);
    co_return;
  }
  hub_node* on = nullptr;
  std::uint8_t port = 0;
  hubs_.for_each([&](hub_node& hub) {
    for (std::uint8_t p = 1; p <= hub_max_ports; ++p)
      if (&hub.ports[p - 1] == s.of) {
        on = &hub;
        port = p;
      }
  });
  if (on == nullptr)
    co_return;
  io::linked_cancel_source request(over_->token());
  const at_work working(*this, *s.of, request); // the hub's task waits for it too (settled())
  const auto off = co_await on->driver.disable_port(port, request.token());
  if (off)
    on->watcher.look_at(port);
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::renew_all()
  requires(reset_wisher<Takers> || ...)
{
  while (!stopping()) {
    spot due;
    each_spot([&](spot s) {
      if (s.of->renewed)
        due = s;
    });
    if (due.of == nullptr)
      co_return;
    due.of->renewed = 0;
    task<void> one = renew(due);
    co_await std::move(one);
  }
}

// ------------------------------------------------------------------------------------ hubs

template <watched_controller H, io::timer_service T, device_taker... Takers>
auto sockets<H, T, Takers...>::node_of(const record* mine) noexcept -> hub_node* {
  hub_node* found = nullptr;
  hubs_.for_each([&](hub_node& hub) {
    if (hub.mine == mine)
      found = &hub;
  });
  return found;
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
bool sockets<H, T, Takers...>::settled(hub_node& hub) noexcept {
  for (const record& r : hub.ports)
    if (r.busy || node_of(&r) != nullptr || (r.address != 0 && !stopping()))
      return false;
  return !hub.driver.busy();
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::let_go(hub_node& hub) {
  for (std::uint8_t port = 1; port <= hub_max_ports; ++port)
    if (hub.ports[port - 1].address != 0) {
      task<void> one = part(hub.spot_of(port));
      co_await std::move(one);
    }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::serve_hub(spot s, const device& found) {
  hub_node hub(*this, s, found); // before the first suspension: `found` is good no longer
  const io::cancel_token stop = hub.stop.token();
  io::error end = io::error::no_buffer_space;
  bool started = false;
  try {
    auto start = hub.driver.start(hub.dev, stop);
    const auto r = co_await std::move(start);
    started = r.has_value();
    if (started) {
      auto watch = hub.watcher.run(stop);
      end = co_await std::move(watch);
    } else {
      end = r.error();
    }
  } catch (const vtr::out_of_space&) { // a frame was refused, before the first device was met
  }
  // Nothing behind it is used any more before this frame goes.
  while (!settled(hub)) {
    if (!stopping()) {
      try {
        task<void> gone = let_go(hub);
        co_await std::move(gone);
      } catch (const vtr::out_of_space&) { // the rest in the next pass
      }
    }
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  }
  if (stop.requested())
    co_return;
  if (end == io::error::no_buffer_space) {
    starve(s);
    co_return;
  }
  hub.driver.stop();
  if (!co_await timers_->sleep_until(timers_->now() + lost_hub_limit, stop))
    co_return; // it was pulled out
  s.of->has = hub_dead;
  tell_failed(s.at, end);
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<io::result<void>> sockets<H, T, Takers...>::try_device(hub_node& hub, std::uint8_t port,
                                                            vtr::lease& scratch, device& out_found,
                                                            bool limited, io::cancel_token stop) {
  io::linked_cancel_source request(stop);
  std::optional<typename T::deadline> limit;
  if (limited)
    limit.emplace(*timers_, request.source(), timers_->now() + root_first_limit);
  auto named = hub.driver.enumerate_port(port, 0, scratch, out_found, request.token());
  io::result<void> r = co_await std::move(named);
  if (r) {
    auto reading =
        read_configuration(root_.bus(), *timers_, out_found, 0, scratch, request.token());
    const auto read = co_await std::move(reading);
    if (!read)
      r = std::unexpected(read.error());
  }
  co_return r; // canceled by `limit` too: the second try says what is wrong
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<bool> sockets<H, T, Takers...>::meet(hub_node& hub, std::uint8_t port, io::cancel_token stop) {
  const spot here = hub.spot_of(port);
  io::error why = io::error::no_buffer_space;
  for (const bool limited : {true, false}) {
    vtr::lease scratch = buffers_.try_acquire();
    if (scratch.empty()) {
      why = io::error::no_buffer_space;
      break;
    }
    device found;
    try {
      auto one = try_device(hub, port, scratch, found, limited, stop);
      const auto r = co_await std::move(one);
      if (r) {
        met(here, found, scratch.bytes());
        co_return true;
      }
      why = r.error();
    } catch (const vtr::out_of_space&) {
      why = io::error::no_buffer_space;
    }
    if (stop.requested() || why == io::error::not_connected || why == io::error::message_too_long ||
        why == io::error::no_buffer_space)
      break;
  }
  if (stop.requested())
    co_return false;
  if (why == io::error::no_buffer_space) {
    if (!here.of->starved) {
      here.of->starved = 1;
      tell_failed(here.at, why);
    }
    vtr::raise<vtr::out_of_space>(io::error::no_buffer_space); // the watcher tries again
  }
  *here.of = record{};
  if (why != io::error::not_connected)
    tell_failed(here.at, why);
  co_return false;
}

// -------------------------------------------------------------------------- run()'s halves

template <watched_controller H, io::timer_service T, device_taker... Takers>
bool sockets<H, T, Takers...>::wished() {
  bool offers = false;
  std::uint8_t number = 0; // of the taker, as records have it
  const auto ask = [&](auto& taker) {
    ++number;
    if constexpr (reset_wisher<std::remove_reference_t<decltype(taker)>>) {
      const usb::wish made = taker.wish();
      if (made == wish::offers)
        offers = true;
      else if (made == wish::reset)
        each_spot([&](spot s) {
          if (s.of->has == number)
            s.of->renewed = 1;
        });
    } else if constexpr (requires { taker.wish(); }) {
      if (taker.wish() == wish::offers)
        offers = true;
    }
  };
  try {
    std::apply([&](auto&... taker) { (ask(taker), ...); }, takers_);
  } catch (...) {
    keep(std::current_exception());
  }
  return offers;
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
void sockets<H, T, Takers...>::mark_offers() {
  each_spot([](spot s) {
    if (s.of->has == nobody)
      s.of->offer = 1;
  });
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::look_after_offers() {
  unsigned looks = 0;
  while (co_await timers_->sleep_until(timers_->now() + look_period, over_->token())) {
    if (wished())
      mark_offers();
    if constexpr ((reset_wisher<Takers> || ...)) {
      try {
        task<void> all = renew_all();
        co_await std::move(all);
      } catch (const vtr::out_of_space&) { // the taker wishes again
      }
    }
    if (++looks == detail::hungry_looks) {
      looks = 0;
      each_spot([](spot s) {
        if (s.of->hungry)
          s.of->offer = 1;
        s.of->hungry = 0;
      });
    }
    while (!failure_ && !stopping()) {
      spot due;
      each_spot([&](spot s) {
        if (s.of->offer)
          due = s;
      });
      if (due.of == nullptr)
        break;
      due.of->offer = 0;
      try {
        task<void> one = offer_again(due);
        co_await std::move(one);
      } catch (const vtr::out_of_space&) {
        due.of->hungry = 1;
      }
    }
    if (failure_) // here, and not where it was thrown: what waits may go on at once
      over_->source().request_cancel();
  }
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::watch_root(vtr::lease& scratch) {
  try {
    co_await root_.run(scratch, over_->token());
  } catch (...) {
    keep(std::current_exception());
  }
  over_->source().request_cancel(); // the controller has stopped, if nothing else
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
template <std::size_t Index>
task<void> sockets<H, T, Takers...>::run_taker() {
  try {
    task<void> all = std::get<Index>(takers_).run(over_->token());
    co_await std::move(all);
    co_return; // it had nothing more to do
  } catch (...) {
    keep(std::current_exception());
  }
  over_->source().request_cancel();
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
template <std::size_t Index>
auto sockets<H, T, Takers...>::taker_tasks() {
  if constexpr (sockets_runner<std::tuple_element_t<Index, std::tuple<Takers...>>>)
    return std::tuple<task<void>>(run_taker<Index>());
  else
    return std::tuple<>();
}

template <watched_controller H, io::timer_service T, device_taker... Takers>
task<void> sockets<H, T, Takers...>::run(io::cancel_token stop) {
  check_begin();
  vtr::lease scratch = buffers_.try_acquire();
  if (scratch.empty())
    vtr::raise<vtr::out_of_space>(io::error::no_buffer_space);
  io::linked_cancel_source over(stop);
  struct running {
    sockets* all;
    running(sockets& a, io::linked_cancel_source& o) noexcept : all(&a) { all->over_ = &o; }
    running(const running&) = delete;
    running& operator=(const running&) = delete;
    ~running() { all->over_ = nullptr; }
  } const now(*this, over);
  if constexpr ((sockets_runner<Takers> || ...)) {
    auto beside = [&]<std::size_t... Index>(std::index_sequence<Index...>) {
      return std::tuple_cat(taker_tasks<Index>()...);
    }(std::index_sequence_for<Takers...>{});
    auto all = std::apply(
        [&](auto&... each) {
          return when_all(watch_root(scratch), look_after_offers(), std::move(each)...);
        },
        beside);
    co_await std::move(all);
  } else {
    co_await when_all(watch_root(scratch), look_after_offers());
  }
  while (tasks_.running != 0)
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  ended_ = stop.requested() || failure_ != nullptr;
  if (failure_)
    std::rethrow_exception(std::exchange(failure_, nullptr));
}

} // namespace vtr::usb
