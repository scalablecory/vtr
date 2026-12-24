// The bodies of usb::shared_bus's member functions and of enumerate_root. Their declarations and
// contracts are in `../shared_bus.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/shared_bus.hpp>

namespace vtr::usb {

template <host_controller H>
void shared_bus<H>::give_back(std::uint8_t address) noexcept {
  if (address == 0 || address > max_address)
    return;
  used_[address / 64] &= ~(std::uint64_t{1} << (address % 64));
  if (port_ != 0 && copy_.address == address) // it was a hub: what it owes has gone with it
    port_ = 0;
}

template <host_controller H>
io::result<std::uint8_t> shared_bus<H>::choose(std::uint8_t address,
                                               std::uint8_t mine) const noexcept {
  if (address != 0) {
    if (address > max_address || (address != mine && in_use(address)))
      return std::unexpected(io::error::invalid_argument);
    return address;
  }
  for (std::uint8_t a = max_address; a != 0; --a)
    if (a == mine || !in_use(a))
      return a;
  return std::unexpected(io::error::no_buffer_space);
}

template <host_controller H>
void shared_bus<H>::left_at(pipe& hub, std::uint8_t port) noexcept {
  hub_ = &hub;
  copy_ = hub;
  copy_.busy = false; // of the pipe itself, not of the copy
  port_ = port;
}

template <host_controller H>
void shared_bus<H>::given(std::uint8_t address) noexcept {
  VTR_ASSERT(held_); // enumerate() without a turn: enumerate_root() is the one for a bus
  used_[address / 64] |= std::uint64_t{1} << (address % 64);
  if (entry_ != nullptr)
    *entry_ = address;
  port_ = 0;
  end_turn();
}

template <host_controller H>
void shared_bus<H>::hub_leaves(const pipe* hub) noexcept {
  if (hub_ != hub)
    return;
  VTR_ASSERT(!asking_);
  hub_ = &copy_;
}

template <host_controller H>
template <io::timer_service T>
task<io::result<void>> shared_bus<H>::hold(T& timers, const pipe* hub, std::uint8_t port,
                                           std::uint8_t mine, io::cancel_token stop) {
  while (held_)
    if (auto r = co_await timers.sleep_until(timers.now() + bus_poll, stop); !r)
      co_return std::unexpected(r.error());
  held_ = true;
  turn taken(*this);
  if (port_ != 0 && !owes(hub, port) && copy_.address != mine) {
    // A port does not leave its reset for this request: that ends first.
    if (auto r = co_await timers.sleep_until(timers.now() + hub_reset_longest, stop); !r)
      co_return std::unexpected(r.error());
    if (port_ != 0) { // its hub is still there
      asking_ = true;
      const auto c =
          co_await control(*h_, timers, *hub_, clear_port_feature(port_, hub_feature::port_enable),
                           vtr::lease{}, stop);
      asking_ = false;
      if (!c.status && c.status.error() != io::error::not_connected && port_ != 0)
        co_return std::unexpected(c.status.error());
      port_ = 0;
    }
  }
  taken.pass_on();
  co_return io::result<void>{};
}

namespace detail {
// A root port whose reset takes the bus's turn at address 0 (reset_root_port's before_reset).
template <class H, class Root>
struct root_turn {
  shared_bus<H>* bus;
  Root* root;
  std::optional<typename shared_bus<H>::turn> turn{};

  port_status port() { return root->port(); }
  void set_port_reset(bool on) {
    if (on)
      turn.emplace(*bus);
    root->set_port_reset(on);
  }
  template <class T>
  task<io::result<void>> before_reset(T& timers, io::cancel_token stop) {
    return bus->hold(timers, nullptr, 0, 0, stop);
  }
};
} // namespace detail

template <host_controller H, root_hub Root, io::timer_service T>
task<io::result<void>> enumerate_root(shared_bus<H>& bus, Root& root, T& timers,
                                      std::uint8_t address, vtr::lease& scratch, device& found,
                                      io::cancel_token stop, time::duration connect_limit) {
  found.address = 0; // and no more yet: a hub that was here may be asked through found.ep0
  detail::root_turn<H, Root> port{&bus, &root};
  const auto speed = co_await reset_root_port(port, timers, stop, connect_limit);
  if (!speed)
    co_return std::unexpected(speed.error());
  const auto chosen = bus.choose(address);
  if (!chosen)
    co_return std::unexpected(chosen.error());
  co_return co_await enumerate(bus, timers, *speed, *chosen, scratch, found, stop);
}

} // namespace vtr::usb
