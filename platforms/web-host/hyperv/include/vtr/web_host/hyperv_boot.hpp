// What a Hyper-V image does around its network adapter (hyperv_adapter.hpp), shared by the
// images that use one and by their simulated twins: the bus connected and the adapter started
// at boot, the adapter's link passed on while it serves, and the reset of an image that cannot
// go on (decision 0207).
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>

namespace vtr::web_host::hyperv_guest {

// What the image does at boot once the hypervisor's own services run.
enum class boot : std::uint8_t {
  netvsc,       // the adapter runs
  no_adapter,   // no bus, or none that offers one: another device is tried
  channel_kept, // the host did not let go of an adapter that failed to start
  canceled,
};

// Connects the bus and starts the first adapter on it; why there is none is said. An adapter
// that is offered and fails to start is tried again, however often: another device would only
// hide it.
template <class Memory>
vtr::task<boot> bring_up(vtr::hyperv::vmbus& bus, vtr::hyperv::vmbus_config config,
                         adapter<Memory>& network, print_fn print, vtr::io::cancel_token stop) {
  try {
    const auto version = co_await bus.connect(config, stop);
    if (!version)
      co_return boot::canceled;
    const auto number = static_cast<unsigned>(*version);
    print("vmbus: version %u.%u\n", number >> 16, number & 0xffff);
  } catch (const vtr::failure& failed) {
    print("vmbus: %s\n", failed.what());
    co_return boot::no_adapter;
  }
  network.say_dropped_offers();
  if (!bus.find_offer(vtr::hyperv::network_class)) {
    print("vmbus: no network adapter offered\n");
    co_return boot::no_adapter;
  }
  const adapter_end end = co_await network.start(stop);
  switch (end) {
  case adapter_end::started:
    co_return boot::netvsc;
  case adapter_end::channel_kept:
    co_return boot::channel_kept;
  default:
    co_return boot::canceled;
  }
}

// The stack and its DHCP client on an adapter with another hardware address than the stack has;
// false if it has the same one. A Tell (below) calls it before it passes a returned link on, and
// then, with IPv6, stack::announce_ipv6. The client goes first: it gives up the lease, which is
// the first adapter's, so that the stack ends what used that address.
template <class Dhcp>
bool take_address(vtr::net::stack& stack, Dhcp& dhcp, vtr::io::mac_address address) noexcept {
  if (stack.mac() == address)
    return false;
  dhcp.set_mac(address);
  stack.set_mac(address);
  return true;
}

// Passes the adapter's link on, the losses and returns of the adapter itself among it. An
// event source of the run loop, so no timer: what changes the link wakes the core. The stack
// is taken to start with its link up.
//
// `Tell` is `bool(bool up, vtr::io::mac_address address) noexcept`, with the adapter's address:
// false while there is nobody to tell yet, and it is asked again at the next poll.
template <class Memory, class Tell>
class link_watch {
public:
  // `network` outlives the object.
  link_watch(const adapter<Memory>& network, Tell tell) noexcept
      : network_(&network), tell_(std::move(tell)) {}
  bool poll() noexcept {
    if (network_->link_up() == up_ || !tell_(!up_, network_->nic.mac()))
      return false;
    up_ = !up_;
    return true;
  }

private:
  const adapter<Memory>* network_;
  Tell tell_;
  bool up_ = true; // as last told
};

// How long an image that cannot go on waits before it resets the machine: nothing outlives
// the reset, so a cause that does would otherwise reset it many times a second.
inline constexpr vtr::time::duration reset_pause = vtr::time::seconds(60);

// Why the image cannot go on: adapter_end::channel_kept.
inline constexpr const char* why = "the host keeps the network adapter's channel";

// Says why the image cannot go on, waits, and calls `reset()`; not if `stop` came first.
template <class Reset>
vtr::task<void> reset_after(vtr::exec::executor& ex, print_fn print, Reset reset,
                            vtr::io::cancel_token stop) {
  print("cannot go on: %s; a reset in %u s\n", why,
        static_cast<unsigned>(reset_pause.ns / 1'000'000'000));
  co_await vtr::io::pause_until(ex, ex.now() + reset_pause, stop);
  if (!stop.requested())
    reset();
}

// Keeps the started adapter feeding `stack` (adapter::keep) until `stop`, and calls `reset()`
// after an end it cannot recover from, as reset_after does. What serves on the stack runs
// beside it, and has no link meanwhile.
template <class Memory, class Reset>
vtr::task<void> keep_or_reset(vtr::exec::executor& ex, adapter<Memory>& network,
                              vtr::net::stack& stack, vtr::buffer_pool& rx_pool, print_fn print,
                              Reset reset, vtr::io::cancel_token stop) {
  const adapter_end end = co_await network.keep(stack, rx_pool, stop);
  if (end != adapter_end::canceled)
    co_await reset_after(ex, print, std::move(reset), stop);
}

} // namespace vtr::web_host::hyperv_guest
