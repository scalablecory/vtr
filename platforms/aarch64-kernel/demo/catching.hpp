// The device demos' catches (gem_demo, usb_demo, xhci_demo): a packet device's receive and
// try_transmit throw their failures (decision 0096), and a demo task that drives a device
// catches them as a service loop does (.claude/rules/errors.md, "Coroutines"): the failure
// is printed with its kind and code, recorded, and the demo ends as failed.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/platform/platform.hpp>

namespace demo {

// What a receive or try_transmit threw, the first time one did (kind none until then).
inline vtr::io::testing::caught device_threw;

// Prints "<who>: <what> threw <kind> (<code>)" and records the first failure.
inline void note_failure(const char* who, const char* what, const vtr::failure& failed) noexcept {
  const auto kind = vtr::io::testing::kind_of(failed);
  if (device_threw.kind == vtr::io::testing::thrown::none)
    device_threw = {kind, failed.code()};
  vtr::platform::print("%s: %s threw %s (%s)\n", who, what, vtr::io::testing::name_of(kind),
                       failed.what());
}

// dev.try_transmit, a failure printed and recorded: true when the frame was queued.
template <class Device>
bool transmit(const char* who, Device& dev, vtr::lease frame) {
  try {
    return dev.try_transmit(std::move(frame)).has_value();
  } catch (const vtr::failure& failed) {
    note_failure(who, "try_transmit", failed);
  }
  return false;
}

// One dev.receive, a failure printed and recorded, then returned as the completion's code
// with no lease (the device released it).
template <class Device>
vtr::task<vtr::io::completion<std::size_t>> receive(const char* who, Device& dev, vtr::lease buffer,
                                                    vtr::io::cancel_token stop = {}) {
  vtr::errc code{};
  try {
    co_return co_await dev.receive(std::move(buffer), stop);
  } catch (const vtr::failure& failed) {
    note_failure(who, "receive", failed);
    code = failed.code();
  }
  co_return vtr::io::completion<std::size_t>{std::unexpected(code), {}};
}

// Whether the failure recorded is `kind` with `code`; the record is cleared either way.
inline bool caught_once(vtr::io::testing::thrown kind, vtr::errc code) noexcept {
  const bool as_expected = device_threw == vtr::io::testing::caught{kind, code};
  device_threw = {};
  return as_expected;
}

// The catches on a running USB ECM function `ecm`: `frame` grown one byte past
// max_segment() is refused, and so is a receive into an empty lease (short of
// receive_room()), each invalid_argument. Prints "<who>: caught a refused frame and a
// refused receive" when both held.
template <class Ecm>
vtr::task<bool> ecm_catches_hold(const char* who, Ecm& ecm, vtr::lease frame) {
  using vtr::io::testing::thrown;
  frame.append(static_cast<std::uint32_t>(ecm.max_segment()) + 1u);
  const bool refused = !transmit(who, ecm, std::move(frame)) &&
                       caught_once(thrown::invalid_argument, vtr::errc::invalid_argument);
  (void)co_await receive(who, ecm, vtr::lease{});
  const bool short_lease = caught_once(thrown::invalid_argument, vtr::errc::invalid_argument);
  if (refused && short_lease)
    vtr::platform::print("%s: caught a refused frame and a refused receive\n", who);
  else
    vtr::platform::print("%s: catches FAILED (frame %d, receive %d)\n", who, refused, short_lease);
  co_return refused&& short_lease;
}

} // namespace demo
