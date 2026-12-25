// Waiting until a network cable is plugged in or pulled out (decision 0246):
//
//   while (const auto in = co_await io::link_change(card, time, stop))
//     dhcp.link(*in);
//
// for every packet device with `link_up()`, `link_changed()` and `ready()`: Intel's and virtio's
// cards, a USB network adapter. Such a device tells of its cable only when it is asked.
#pragma once

#include <concepts>
#include <optional>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

// A packet device that knows whether its cable is in. `link_changed()` looks, and gives the
// state if it is another one than at the last look. `ready()` is false once the device is gone or
// was shut down.
template <class Card>
concept link_device = requires(Card& card, const Card& looked_at) {
  { card.link_changed() } -> std::convertible_to<std::optional<bool>>;
  { looked_at.ready() } -> std::convertible_to<bool>;
};

// How often link_change looks.
inline constexpr time::duration link_look_period = time::milliseconds(250);

// The next change of `card`'s cable: true when it is in. It looks at once, then four times a
// second, and so misses a cable that is out for less than that. Nobody else calls the card's
// link_changed() meanwhile, or each gets a part of the changes. `card` and `time` outlive the
// wait. One coroutine frame, and nothing else is allocated.
// canceled is returned. Throws: `io_failure` (io_failure) when the card is gone or was shut down.
template <link_device Card, timer_service Timers>
task<result<bool>> link_change(Card& card, Timers& time, cancel_token stop = {}) {
  for (;;) {
    const std::optional<bool> in = card.link_changed();
    if (!card.ready()) // first: a card that is gone says that its cable is out, too
      raise_failure(error::io_failure);
    if (in)
      co_return *in;
    const auto slept = co_await time.sleep_until(time.now() + link_look_period, stop);
    if (!slept)
      co_return std::unexpected(error::canceled);
  }
}

} // namespace vtr::io
