// A host that a test moves by hand, over a wire (wire.hpp): running_host.hpp's, as plain functions
// that return when the thing is done. It judges the device. Hosted tests only.
//
//   hand_host host(cable, [&] { device.poll(); });
//   host.meet();                                    // reset, address, descriptors, configuration
//   host.in(2);                                     // one IN transaction
//   CHECK(host.faults.empty());
//
// The device's program runs in `work`, called after each step of the wire. It may let time pass
// itself (wire::pass()), as a simulated processor does.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/testing/running_host.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace vtr::usb_device::testing {

// The host (above). The wire outlives it. Each function is running_host's of that name.
class hand_host : public running_host {
public:
  hand_host(wire& cable, std::function<void()> work)
      : running_host(cable), work_(std::move(work)) {}

  // Ticks between two calls of `work`, while a packet is on the wire and else.
  std::uint64_t busy_step = ticks_per_us, idle_step = 20 * ticks_per_us;

  void idle(std::uint64_t ticks) { finish(wait(ticks)); }
  void reset() { finish(running_host::reset()); }
  outcome run(token what, std::uint8_t endpoint, const payload& data = {}) {
    return finish(running_host::run(what, endpoint, data));
  }
  outcome in(std::uint8_t endpoint, std::size_t longest = packet_room) {
    return finish(running_host::in(endpoint, longest));
  }
  answer out(std::uint8_t endpoint, std::span<const std::byte> bytes) {
    return finish(running_host::out(endpoint, bytes));
  }
  bool setup(const usb::setup_packet& request) { return finish(running_host::setup(request)); }
  control_result control(const usb::setup_packet& request, std::span<const std::byte> give = {}) {
    return finish(running_host::control(request, give));
  }
  bool meet() { return finish(running_host::meet()); }
  bool choose(std::uint8_t configuration) { return finish(running_host::choose(configuration)); }

private:
  task<void> wait(std::uint64_t ticks) { co_await running_host::idle(ticks); }
  template <class T>
  T finish(task<T> what) {
    what.handle().resume();
    while (!what.done()) {
      cable_->pass(waits_for_cable() ? busy_step : std::min(idle_step, wakes_at() - cable_->now()));
      work_();
      go_on_if_due();
    }
    what.handle().promise().rethrow_failure();
    return what.handle().promise().take();
  }

  std::function<void()> work_;
};

} // namespace vtr::usb_device::testing
