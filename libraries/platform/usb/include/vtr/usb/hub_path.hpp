// The path to a CDC-ECM function behind a hub on the root port (recovery.hpp's path
// concept; the Pi 3B's LAN9514 hub, QEMU's usb-hub on raspi3b). attach() resets the root
// port, enumerates the hub at address 1, starts it (hub_device: configuration, port
// power) and enumerates its ports in turn, a device on port p at address 1 + p, until one
// has the function (`Finder`; enumerate_port leaves a device that failed behind a disabled
// port). present() reads that port's status: the device is there while the port is
// connected and enabled with no connection change (a device unplugged and plugged again
// between two looks shows the change). The hub's status-change endpoint is not read
// (hub_watch.hpp does, for devices on every port; not on a hub this path has).
//
// The hub's reads take their buffers from the pool given to the constructor.
//
// `Finder` says which function a port's device has: its static find(h, timers, device,
// scratch, stop) gives the function's description (what the device's start() takes) or
// an error for a device without it. ecm_finder (find_function, recovery.hpp) by default;
// another driver's (lan95xx::function_finder) puts its function behind the same
// supervisor.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/recovery.hpp>

namespace vtr::usb::cdc {

template <host_controller H, io::timer_service T, class Pool, class Finder = ecm_finder>
  requires root_hub<H>
class hub_path {
public:
  using function_type = typename Finder::function_type;
  static constexpr std::uint8_t hub_address = 1;

  // `pool`: the hub's (hub_device); it outlives the path.
  hub_path(H& h, T& timers, Pool& pool) noexcept
      : h_(&h), timers_(&timers), hub_(h, timers, pool) {}
  hub_path(const hub_path&) = delete;
  hub_path& operator=(const hub_path&) = delete;

  [[gnu::noinline]] task<io::result<function_type>> attach(vtr::lease& scratch,
                                                           io::cancel_token stop) {
    hub_.stop(); // from the last start
    port_ = 0;
    auto spd = co_await reset_root_port(*h_, *timers_, stop);
    if (!spd)
      co_return std::unexpected(spd.error());
    // Each large step in a frame of its own, one after the other: Clang may make a task that is
    // awaited where it is called a part of this one.
    {
      auto found = enumerate(*h_, *timers_, *spd, hub_address, scratch, hub_dev_, stop);
      if (auto r = co_await std::move(found); !r)
        co_return std::unexpected(r.error());
    }
    {
      auto started = hub_.start(hub_dev_, stop);
      if (auto r = co_await std::move(started); !r)
        co_return std::unexpected(r.error());
    }
    for (std::uint8_t p = 1; p <= hub_.ports(); ++p) {
      const auto address = static_cast<std::uint8_t>(hub_address + p);
      {
        auto found = hub_.enumerate_port(p, address, scratch, function_, stop);
        if (!co_await std::move(found))
          continue;
      }
      if (auto f = co_await Finder::find(*h_, *timers_, function_, scratch, stop)) {
        port_ = p;
        co_return *f;
      }
    }
    co_return std::unexpected(io::error::not_connected);
  }

  task<bool> present(io::cancel_token stop) {
    const port_status rp = h_->port();
    if (!rp.connected || !rp.enabled || !hub_.ready() || port_ == 0)
      co_return false;
    const auto s = co_await hub_.port_status(port_, stop);
    // A request refused for want of a resource (no_buffer_space: a transfer slot, a
    // buffer) or canceled says nothing of the port: it counts as present, and the next
    // check asks again. A hub that did not answer within request_limit is lost.
    if (!s)
      co_return s.error() == io::error::no_buffer_space || s.error() == io::error::canceled;
    co_return s->connected() && s->enabled() && !s->connection_changed();
  }

  [[nodiscard]] device& function() noexcept { return function_; }
  [[nodiscard]] device& hub_dev() noexcept { return hub_dev_; }
  [[nodiscard]] usb::hub_device<H, T, Pool>& hub() noexcept { return hub_; }
  // The hub port of the function attach() found (0: none).
  [[nodiscard]] std::uint8_t port() const noexcept { return port_; }

private:
  H* h_;
  T* timers_;
  usb::hub_device<H, T, Pool> hub_;
  device hub_dev_{}, function_{};
  std::uint8_t port_ = 0;
};

} // namespace vtr::usb::cdc
